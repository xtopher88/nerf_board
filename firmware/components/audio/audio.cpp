// Sound: I2S to the MAX98357A, the amplifier order, a small mixer, tones and WAV clips. See README.md.
#include "audio/audio.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>

#include "board/board.h"
#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nerf_core/flash_pause.h"
#include "nerf_core/hwtest.h"
#include "nerf_core/json.h"
#include "sdkconfig.h"
#include "wav.h"

namespace audio {

// A sound loaded once and played many times. Each voice or message playing it holds a reference.
struct Clip {
    std::atomic<int> refs{1};
    int16_t* data = nullptr;
    uint32_t len = 0;  // samples at the output rate
};

namespace {

const char* TAG = "audio";

constexpr uint32_t kRate = CONFIG_NERF_AUDIO_RATE;
constexpr int kFrames = CONFIG_NERF_AUDIO_DMA_FRAMES;  // frames per DMA buffer = mixer block
constexpr int kDescs = CONFIG_NERF_AUDIO_DMA_DESC_NUM;
constexpr size_t kBlockBytes = kFrames * 2 * sizeof(int16_t);  // stereo 16-bit
constexpr int kTaskCore = 1;
constexpr int kTaskStack = 4096;

// The MAX98357A plays the left slot (AMP_SD high). In the ESP32-S3 16-bit stereo buffer the left sample comes
// first. To check with a logic analyser: the sound must be in the WS-low half of each frame (Philips format).
constexpr int kLeft = 0;
constexpr int kRight = 1;

// Fades (in output samples).
constexpr uint32_t kToneFade = kRate * 5 / 1000;     // 5 ms at both ends of a tone
constexpr uint32_t kClipFade = kRate / 1000;         // 1 ms at both ends of a clip: no click from a non-zero start
constexpr uint32_t kReleaseFade = kRate * 5 / 1000;  // stop(), off(), flash pause

constexpr uint32_t kBlockUs = static_cast<uint32_t>(1000000ull * kFrames / kRate);
constexpr uint32_t kIdleBlocks = static_cast<uint32_t>(1000ull * CONFIG_NERF_AUDIO_IDLE_OFF_MS / (kBlockUs ? kBlockUs : 1));
constexpr uint32_t kWakeBlocks = static_cast<uint32_t>((CONFIG_NERF_AUDIO_AMP_WAKE_MS * 1000ull + kBlockUs - 1) / kBlockUs);
constexpr size_t kMaxClipBytes = static_cast<size_t>(CONFIG_NERF_AUDIO_MAX_CLIP_KB) * 1024;

static_assert(kFrames * 2 * sizeof(int16_t) <= 4092, "DMA buffer larger than one descriptor");
static_assert(kRate >= 8000 && kRate <= 48000, "CONFIG_NERF_AUDIO_RATE out of range");

// ---- Messages to the audio task ----

enum class Op : uint8_t { Tone, Clip, Stop, StopId, Hold, Off, Pause };

struct Msg {
    Op op;
    bool flag;          // Hold: on/off; Clip: loop
    uint32_t id;        // Clip, StopId
    uint16_t gain;      // Q15, per voice
    uint32_t inc;       // Tone: phase increment
    float inc_mul;      // Tone: increment multiplier per block (sweep), 1 for a plain tone
    uint32_t len;       // samples
    int16_t* data;      // Clip: owned by the message until the task takes it
    Clip* clip;         // Clip: a loaded clip (data is its samples); the message holds one reference
    SemaphoreHandle_t done;  // Off, Pause: given when the amplifier is off
};

// ---- Voices: touched only by the audio task ----

enum class Kind : uint8_t { Idle, Tone, Clip };

struct Voice {
    Kind kind;
    bool loop;          // Clip: start again at the end
    bool looped;        // it has: no fade-in at the joins
    uint32_t id;        // Clip: the caller's id, reported when the voice ends; 0 once reported
    uint32_t serial;    // start order, for stealing the oldest
    uint32_t pos;       // samples played
    uint32_t len;       // total samples
    uint32_t fade;      // edge fade length
    uint32_t release;   // samples left of a release fade, when release_len != 0
    uint32_t release_len;
    int32_t gain;       // Q15
    uint32_t phase;     // Tone
    uint32_t inc;
    float inc_f;
    float inc_mul;
    int16_t* data;      // Clip (PSRAM); freed by the task when the voice ends
    Clip* clip;         // a loaded clip: data is its samples, released (not freed) when the voice ends
};

DRAM_ATTR Voice g_voices[kVoices];
DRAM_ATTR int32_t g_acc[kFrames];
DRAM_ATTR int16_t g_sine[257];  // one period + guard, filled in init()
WORD_ALIGNED_ATTR DRAM_ATTR int16_t g_out[kFrames * 2];
uint32_t g_serial = 0;

// ---- Shared state ----

i2s_chan_handle_t g_tx = nullptr;
QueueHandle_t g_q = nullptr;
TaskHandle_t g_task = nullptr;
SemaphoreHandle_t g_started = nullptr;   // task -> init(): channel created (or not)
SemaphoreHandle_t g_pause_done = nullptr;
SemaphoreHandle_t g_off_done = nullptr;
SemaphoreHandle_t g_api = nullptr;       // serialises off() and the pause hook's waits
QueueHandle_t g_finished = nullptr;      // ids of clips that ended (uint32_t), task -> take_finished()
std::atomic<uint32_t> g_next_id{0};
esp_err_t g_start_err = ESP_FAIL;

std::atomic<bool> g_ready{false};
std::atomic<bool> g_paused{false};
std::atomic<bool> g_amp_on{false};
std::atomic<bool> g_hold{false};
std::atomic<int> g_active{0};
std::atomic<float> g_volume{1.0f};
std::atomic<uint32_t> g_write_errors{0};
std::atomic<uint32_t> g_amp_starts{0};
std::atomic<uint32_t> g_bclk_hz{0};
DRAM_ATTR volatile uint32_t g_underruns = 0;  // written by the I2S ISR only

// ---- I2S ----

// The driver calls this when a DMA buffer was sent before the task refilled it (the free-buffer queue was full).
// With auto_clear the buffer then holds zeros, so an underrun is a gap of silence, not a repeat.
bool IRAM_ATTR on_send_overflow(i2s_chan_handle_t, i2s_event_data_t*, void*) {
    g_underruns = g_underruns + 1;
    return false;
}

esp_err_t create_channel() {
    i2s_chan_config_t cc = {};
    cc.id = I2S_NUM_0;
    cc.role = I2S_ROLE_MASTER;
    cc.dma_desc_num = kDescs;
    cc.dma_frame_num = kFrames;
    cc.auto_clear_after_cb = true;  // a buffer not refilled in time plays silence
    cc.auto_clear_before_cb = false;
    cc.intr_priority = 0;
    esp_err_t err = i2s_new_channel(&cc, &g_tx, nullptr);
    if (err != ESP_OK) return err;

    i2s_std_config_t sc = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(kRate),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {},
    };
    sc.gpio_cfg.mclk = I2S_GPIO_UNUSED;  // the MAX98357A needs no master clock
    sc.gpio_cfg.bclk = pins::I2S_BCLK;
    sc.gpio_cfg.ws = pins::I2S_LRCLK;
    sc.gpio_cfg.dout = pins::I2S_DOUT;
    sc.gpio_cfg.din = I2S_GPIO_UNUSED;
    err = i2s_channel_init_std_mode(g_tx, &sc);
    if (err == ESP_OK) {
        i2s_event_callbacks_t cbs = {};
        cbs.on_send_q_ovf = on_send_overflow;
        err = i2s_channel_register_event_callback(g_tx, &cbs, nullptr);
    }
    if (err == ESP_OK) {
        i2s_chan_info_t info = {};
        if (i2s_channel_get_info(g_tx, &info) == ESP_OK) g_bclk_hz = info.bclk_hz;
    }
    if (err != ESP_OK) {
        i2s_del_channel(g_tx);
        g_tx = nullptr;
    }
    return err;
}

void write_block(const int16_t* buf) {
    size_t written = 0;
    if (i2s_channel_write(g_tx, buf, kBlockBytes, &written, 100) != ESP_OK || written != kBlockBytes)
        g_write_errors.fetch_add(1, std::memory_order_relaxed);
}

void write_silence(uint32_t blocks) {
    memset(g_out, 0, sizeof g_out);
    for (uint32_t i = 0; i < blocks; ++i) write_block(g_out);
}

// Off -> on: clocks with silence first, then AMP_SD high, then the wake time in silence.
void amp_start() {
    if (g_amp_on) return;
    if (i2s_channel_enable(g_tx) != ESP_OK) {
        g_write_errors.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    write_silence(1);  // returns once the first DMA buffer has gone out: BCLK and LRCLK are running
    gpio_set_level(pins::AMP_SD, 1);
    write_silence(kWakeBlocks);
    g_amp_on = true;
    g_amp_starts.fetch_add(1, std::memory_order_relaxed);
}

// On -> off. Called only after at least kDescs silent blocks, so the DMA ring is already silent: AMP_SD low, one more
// silent block with the clocks running, then stop I2S.
void amp_stop() {
    if (!g_amp_on) return;
    gpio_set_level(pins::AMP_SD, 0);
    write_silence(1);
    i2s_channel_disable(g_tx);
    g_amp_on = false;
}

// ---- Mixer ----

inline int32_t IRAM_ATTR sine(uint32_t phase) {
    uint32_t i = phase >> 24;
    int32_t frac = static_cast<int32_t>((phase >> 9) & 0x7FFF);
    int32_t a = g_sine[i];
    int32_t b = g_sine[i + 1];
    return a + (((b - a) * frac) >> 15);
}

// Mixes one block into g_out (left slot). Returns the number of voices still sounding.
int IRAM_ATTR mix_block(int32_t master) {
    memset(g_acc, 0, sizeof g_acc);
    int active = 0;
    for (Voice& v : g_voices) {
        if (v.kind == Kind::Idle) continue;
        const int32_t g = (v.gain * master) >> 15;
        for (int i = 0; i < kFrames; ++i) {
            if (v.loop && v.pos >= v.len && !v.release_len) {
                v.pos = 0;
                v.looped = true;
            }
            if (v.pos >= v.len || (v.release_len && v.release == 0)) {
                v.kind = Kind::Idle;
                break;
            }
            int32_t env = 32767;
            if (v.pos < v.fade && !v.looped) env = static_cast<int32_t>(v.pos * 32767u / v.fade);
            const uint32_t rem = v.len - v.pos;
            if (rem < v.fade && !v.loop) {
                int32_t e = static_cast<int32_t>(rem * 32767u / v.fade);
                if (e < env) env = e;
            }
            if (v.release_len) {
                int32_t e = static_cast<int32_t>(v.release * 32767u / v.release_len);
                if (e < env) env = e;
                --v.release;
            }
            int32_t s;
            if (v.kind == Kind::Tone) {
                s = sine(v.phase);
                v.phase += v.inc;
            } else {
                s = v.data[v.pos];
            }
            g_acc[i] += (((s * env) >> 15) * g) >> 15;
            ++v.pos;
        }
        if (v.kind == Kind::Tone && v.inc_mul != 1.0f) {  // sweep: glide once per block
            v.inc_f *= v.inc_mul;
            v.inc = static_cast<uint32_t>(static_cast<int32_t>(v.inc_f));
        }
        if (v.kind != Kind::Idle) ++active;
    }
    for (int i = 0; i < kFrames; ++i) {
        int32_t s = g_acc[i];
        if (s > 32767) s = 32767;
        if (s < -32768) s = -32768;
        g_out[2 * i + kLeft] = static_cast<int16_t>(s);
        g_out[2 * i + kRight] = 0;
    }
    return active;
}

// ---- Task-side message handling ----

// The samples a voice or message holds: a clip's reference is released, a one-off buffer freed.
void drop_samples(int16_t* data, Clip* clip);

void drop_samples(int16_t* data, Clip* clip) {
    if (clip) {
        if (clip->refs.fetch_sub(1) == 1) {
            heap_caps_free(clip->data);
            delete clip;
        }
    } else {
        heap_caps_free(data);
    }
}

void report_finished(uint32_t id) {
    if (!id || !g_finished) return;
    if (xQueueSend(g_finished, &id, 0) != pdTRUE) {  // full: drop the oldest
        uint32_t old;
        xQueueReceive(g_finished, &old, 0);
        xQueueSend(g_finished, &id, 0);
    }
}

// Voices that went idle in the mixer: report their ids (the mixer itself only marks them idle).
void report_idle() {
    for (Voice& v : g_voices) {
        if (v.kind == Kind::Idle && v.id) {
            report_finished(v.id);
            v.id = 0;
        }
    }
}

void free_idle_clips() {
    for (Voice& v : g_voices) {
        if (v.kind == Kind::Idle && v.data) {
            drop_samples(v.data, v.clip);
            v.data = nullptr;
            v.clip = nullptr;
        }
    }
}

void release_all() {
    for (Voice& v : g_voices) {
        if (v.kind == Kind::Idle || v.release_len) continue;
        v.release_len = kReleaseFade;
        v.release = kReleaseFade;
    }
}

Voice& take_voice() {
    Voice* best = nullptr;
    for (Voice& v : g_voices) {
        if (v.kind == Kind::Idle) {
            best = &v;
            break;
        }
        if (!best || static_cast<int32_t>(v.serial - best->serial) < 0) best = &v;
    }
    if (best->data) {  // stealing a clip voice: its buffer goes
        drop_samples(best->data, best->clip);
        best->data = nullptr;
        best->clip = nullptr;
    }
    report_finished(best->id);
    *best = Voice{};
    best->serial = ++g_serial;
    return *best;
}

struct TaskState {
    bool off_pending = false;
    SemaphoreHandle_t off_sem = nullptr;
    bool pause_pending = false;
    SemaphoreHandle_t pause_sem = nullptr;
};

void handle(const Msg& m, TaskState& st) {
    switch (m.op) {
        case Op::Tone:
        case Op::Clip: {
            if (g_paused || st.off_pending || st.pause_pending) {  // a write started after the request was sent
                if (m.data) drop_samples(m.data, m.clip);
                report_finished(m.id);
                return;
            }
            Voice& v = take_voice();
            v.len = m.len;
            v.gain = m.gain;
            if (m.op == Op::Tone) {
                v.kind = Kind::Tone;
                v.fade = kToneFade;
                v.inc = m.inc;
                v.inc_f = static_cast<float>(m.inc);
                v.inc_mul = m.inc_mul;
            } else {
                v.kind = Kind::Clip;
                v.fade = kClipFade;
                v.data = m.data;
                v.clip = m.clip;
                v.inc_mul = 1.0f;
                v.id = m.id;
                v.loop = m.flag;
            }
            if (v.fade * 2 > v.len) v.fade = v.len / 2;
            if (v.fade == 0) v.fade = 1;
            break;
        }
        case Op::Stop: release_all(); break;
        case Op::StopId:
            for (Voice& v : g_voices) {
                if (v.kind == Kind::Idle || v.id != m.id || v.release_len) continue;
                v.release_len = kReleaseFade;
                v.release = kReleaseFade;
            }
            break;
        case Op::Hold:
            g_hold = m.flag;
            if (!m.flag) {
                release_all();
                st.off_pending = true;  // turn off as soon as it is silent, not after the idle time
            }
            break;
        case Op::Off:
            g_hold = false;
            release_all();
            st.off_pending = true;
            st.off_sem = m.done;
            break;
        case Op::Pause:
            g_hold = false;
            release_all();
            st.pause_pending = true;
            st.pause_sem = m.done;
            break;
    }
}

void finish_pending(TaskState& st) {
    if (st.off_pending) {
        st.off_pending = false;
        if (st.off_sem) xSemaphoreGive(st.off_sem);
        st.off_sem = nullptr;
    }
    if (st.pause_pending) {
        st.pause_pending = false;
        if (st.pause_sem) xSemaphoreGive(st.pause_sem);
        st.pause_sem = nullptr;
    }
}

int count_active() {
    int n = 0;
    for (const Voice& v : g_voices) n += v.kind != Kind::Idle;
    return n;
}

void audio_task(void*) {
    g_start_err = create_channel();
    xSemaphoreGive(g_started);
    if (g_start_err != ESP_OK) {
        vTaskDelete(nullptr);
        return;
    }

    TaskState st;
    uint32_t silent_blocks = 0;
    Msg m;
    for (;;) {
        if (!g_amp_on) {
            // Asleep: I2S stopped, amplifier off. Wait for a request.
            finish_pending(st);  // nothing to fade: the amplifier is already off
            report_idle();
            free_idle_clips();
            if (xQueueReceive(g_q, &m, portMAX_DELAY) != pdTRUE) continue;
            handle(m, st);
            while (xQueueReceive(g_q, &m, 0) == pdTRUE) handle(m, st);
            if (st.off_pending || st.pause_pending) continue;
            if (count_active() == 0 && !g_hold) continue;
            amp_start();
            silent_blocks = 0;
            if (!g_amp_on) continue;  // enable failed; counted in write_errors
        }

        while (xQueueReceive(g_q, &m, 0) == pdTRUE) handle(m, st);

        const float vol = g_volume.load(std::memory_order_relaxed);
        const int32_t master = static_cast<int32_t>(vol * kVolumeCeiling * 32767.0f);
        const int active = mix_block(master);
        g_active.store(active, std::memory_order_relaxed);
        write_block(g_out);
        report_idle();
        free_idle_clips();

        silent_blocks = active ? 0 : silent_blocks + 1;
        // kDescs silent blocks written means the DMA ring holds only silence: safe to lower AMP_SD.
        const bool ring_silent = silent_blocks >= static_cast<uint32_t>(kDescs);
        if (ring_silent && (st.off_pending || st.pause_pending)) {
            amp_stop();
            finish_pending(st);
        } else if (ring_silent && !g_hold && silent_blocks >= kIdleBlocks) {
            amp_stop();
        }
    }
}

// ---- Caller side ----

bool send(const Msg& m, TickType_t wait = pdMS_TO_TICKS(20)) {
    return g_q && xQueueSend(g_q, &m, wait) == pdTRUE;
}

uint16_t q15(float x) {
    if (!(x > 0.0f)) return 0;
    if (x >= 1.0f) return 32767;
    return static_cast<uint16_t>(x * 32767.0f);
}

uint32_t phase_inc(float hz) { return static_cast<uint32_t>(hz / static_cast<float>(kRate) * 4294967296.0f); }

bool hz_ok(uint32_t hz) { return hz >= 20 && hz <= kRate * 45 / 100; }

void on_flash_pause(bool paused) {
    g_paused = paused;
    if (!paused || !g_ready) return;
    // Fade out and turn the amplifier off before the write stalls the cache. Waits at most ~50 ms (the fade is
    // 5 ms plus kDescs + 1 blocks).
    xSemaphoreTake(g_api, portMAX_DELAY);
    xSemaphoreTake(g_pause_done, 0);  // clear a late give from an earlier timeout
    Msg m = {};
    m.op = Op::Pause;
    m.done = g_pause_done;
    if (send(m)) {
        if (xSemaphoreTake(g_pause_done, pdMS_TO_TICKS(50)) != pdTRUE)
            ESP_LOGW(TAG, "flash pause: amplifier not off within 50 ms");
    }
    xSemaphoreGive(g_api);
}

esp_err_t check_can_play() {
    if (!g_ready) return ESP_ERR_INVALID_STATE;
    if (g_paused) return ESP_ERR_INVALID_STATE;
    return ESP_OK;
}

// ---- WAV loading ----

size_t read_file(void* ctx, uint32_t offset, void* dst, size_t n) {
    FILE* f = static_cast<FILE*>(ctx);
    if (fseek(f, static_cast<long>(offset), SEEK_SET) != 0) return 0;
    return fread(dst, 1, n, f);
}

void* alloc_audio(size_t bytes) {
    void* p = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : heap_caps_malloc(bytes, MALLOC_CAP_8BIT);
}

struct LoadResult {
    int16_t* data = nullptr;
    uint32_t len = 0;  // samples at kRate
    wav::Info info;
    uint32_t load_ms = 0;
};

FileAccess g_file_access = {nullptr, nullptr};

// The drive, held for one load (see set_file_access).
class DriveHold {
public:
    DriveHold() : token_(g_file_access.begin ? g_file_access.begin() : nullptr) {}
    ~DriveHold() {
        if (token_ && g_file_access.end) g_file_access.end(token_);
    }
    DriveHold(const DriveHold&) = delete;
    DriveHold& operator=(const DriveHold&) = delete;

private:
    void* token_;
};

esp_err_t load_wav(const char* path, LoadResult& r, const char** reason) {
    const int64_t t0 = esp_timer_get_time();
    DriveHold drive;
    FILE* f = fopen(path, "rb");
    if (!f) {
        *reason = "cannot open the file (is the drive mounted, and the path under /data?)";
        return ESP_ERR_NOT_FOUND;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    if (size <= 0) {
        fclose(f);
        *reason = "empty file";
        return ESP_ERR_NOT_SUPPORTED;
    }
    wav::Error we = wav::parse(read_file, f, static_cast<uint32_t>(size), r.info);
    if (we != wav::Error::None) {
        fclose(f);
        *reason = wav::describe(we);
        return we == wav::Error::Io ? ESP_FAIL : ESP_ERR_NOT_SUPPORTED;
    }
    const uint32_t frames = r.info.frames();
    const size_t out_len = wav::resampled_length(frames, r.info.rate, kRate);
    if (out_len * sizeof(int16_t) > kMaxClipBytes) {
        fclose(f);
        *reason = "sound too long for CONFIG_NERF_AUDIO_MAX_CLIP_KB after conversion";
        return ESP_ERR_INVALID_SIZE;
    }

    auto* mono = static_cast<int16_t*>(alloc_audio(frames * sizeof(int16_t)));
    // Read in chunks of whole frames (PCM) or whole blocks (IMA ADPCM, decoded block by block into the same buffer).
    const size_t ba = r.info.block_align;
    const size_t chunk = ba > 4096 ? ba : 4096 - 4096 % ba;
    auto* raw = static_cast<uint8_t*>(malloc(chunk));
    if (!mono || !raw) {
        fclose(f);
        heap_caps_free(mono);
        free(raw);
        *reason = "out of memory";
        return ESP_ERR_NO_MEM;
    }
    size_t done = 0;
    bool io_ok = fseek(f, static_cast<long>(r.info.data_offset), SEEK_SET) == 0;
    if (r.info.adpcm()) {
        size_t left = r.info.data_bytes;
        while (io_ok && done < frames && left > 0) {
            const size_t want = left < chunk ? left : chunk;
            const size_t got = fread(raw, 1, want, f);
            for (size_t at = 0; at < got && done < frames; at += ba)
                done += wav::ima_decode_block(raw + at, got - at < ba ? got - at : ba, r.info, mono + done,
                                              frames - done);
            left -= got;
            if (got < want) break;
        }
    } else {
        const size_t frames_per_chunk = chunk / ba;
        while (io_ok && done < frames) {
            size_t n = frames - done < frames_per_chunk ? frames - done : frames_per_chunk;
            size_t got = fread(raw, ba, n, f);
            if (got == 0) break;
            wav::to_mono16(raw, got, r.info, mono + done);
            done += got;
            if (got < n) break;
        }
    }
    fclose(f);
    free(raw);
    if (done == 0) {
        heap_caps_free(mono);
        *reason = "read error";
        return ESP_FAIL;
    }

    if (r.info.rate == kRate) {
        r.data = mono;
        r.len = static_cast<uint32_t>(done);
    } else {
        size_t n_out = wav::resampled_length(done, r.info.rate, kRate);
        auto* out = static_cast<int16_t*>(alloc_audio(n_out * sizeof(int16_t)));
        if (!out) {
            heap_caps_free(mono);
            *reason = "out of memory";
            return ESP_ERR_NO_MEM;
        }
        r.len = static_cast<uint32_t>(wav::resample_linear(mono, done, r.info.rate, out, n_out, kRate));
        r.data = out;
        heap_caps_free(mono);
    }
    r.load_ms = static_cast<uint32_t>((esp_timer_get_time() - t0) / 1000);
    return ESP_OK;
}

esp_err_t start_clip(LoadResult& r, float volume, uint32_t id = 0, bool loop = false) {
    Msg m = {};
    m.op = Op::Clip;
    m.gain = q15(volume);
    m.len = r.len;
    m.data = r.data;
    m.id = id;
    m.flag = loop;
    if (!send(m)) {
        heap_caps_free(r.data);
        r.data = nullptr;
        return ESP_ERR_TIMEOUT;
    }
    r.data = nullptr;  // the task owns it now
    return ESP_OK;
}

// ---- Status and commands ----

void status(hwtest::JsonWriter& w) {
    w.begin_object()
        .kv("ok", g_ready.load())
        .kv("rate", static_cast<unsigned>(kRate))
        .kv("bclk_hz", static_cast<unsigned>(g_bclk_hz.load()))
        .kv("playing", g_active.load() > 0)
        .kv("voices", g_active.load())
        .kv("amp_on", g_amp_on.load())
        .kv("amp_hold", g_hold.load())
        .kv("amp_starts", static_cast<unsigned>(g_amp_starts.load()))
        .kv("volume", static_cast<double>(g_volume.load()), 2)
        .kv("ceiling", static_cast<double>(kVolumeCeiling), 2)
        .kv("flash_paused", g_paused.load())
        .kv("underruns", static_cast<unsigned>(g_underruns))
        .kv("write_errors", static_cast<unsigned>(g_write_errors.load()))
        .end_object();
}

hwtest::Result report(hwtest::Context& c, esp_err_t err, const char* what) {
    if (err == ESP_OK) return hwtest::Result::Pass;
    c.printf("%s failed: %s%s\n", what, esp_err_to_name(err),
             g_paused ? " (the flash is being written: sound is paused)" : "");
    return hwtest::Result::Fail;
}

hwtest::Result cmd_tone(hwtest::Context& c) {
    long hz = c.arg_int(1, 1000);
    long ms = c.arg_int(2, 500);
    float vol = c.arg_float(3, 0.5f);
    if (hz < 0 || ms < 0) return report(c, ESP_ERR_INVALID_ARG, "snd.tone");
    esp_err_t err = tone(static_cast<uint32_t>(hz), static_cast<uint32_t>(ms), vol);
    if (err != ESP_OK) return report(c, err, "snd.tone");
    c.printf("tone %ld Hz, %ld ms, volume %.2f (master %.2f x ceiling %.2f)\n", hz, ms, static_cast<double>(vol),
             static_cast<double>(volume()), static_cast<double>(kVolumeCeiling));
    vTaskDelay(pdMS_TO_TICKS(ms + 50));
    c.printf("ask: did you hear a steady %ld Hz tone for about %ld ms, with no click or pop at the start or end?\n",
             hz, ms);
    return hwtest::Result::Info;
}

hwtest::Result cmd_sweep(hwtest::Context& c) {
    long from = c.arg_int(1, 100);
    long to = c.arg_int(2, static_cast<long>(kRate * 45 / 100));
    long ms = c.arg_int(3, 3000);
    if (from < 0 || to < 0 || ms < 0) return report(c, ESP_ERR_INVALID_ARG, "snd.sweep");
    esp_err_t err = sweep(static_cast<uint32_t>(from), static_cast<uint32_t>(to), static_cast<uint32_t>(ms), 0.5f);
    if (err != ESP_OK) return report(c, err, "snd.sweep");
    c.printf("sweep %ld -> %ld Hz over %ld ms\n", from, to, ms);
    vTaskDelay(pdMS_TO_TICKS(ms + 50));
    c.printf("ask: did the tone glide smoothly from low to high, with no rattle, buzz, dropout or click?\n");
    return hwtest::Result::Info;
}

hwtest::Result cmd_play(hwtest::Context& c) {
    // The arguments joined with single spaces: file names may have spaces in them.
    std::string joined;
    for (int i = 1; i <= c.nargs(); ++i) {
        if (i > 1) joined += ' ';
        joined += c.arg(i);
    }
    const char* path = joined.empty() ? nullptr : joined.c_str();
    if (!path) {
        c.printf("usage: snd.play <path>, e.g. snd.play /data/sounds/shot.wav\n");
        return hwtest::Result::Fail;
    }
    esp_err_t err = check_can_play();
    if (err != ESP_OK) return report(c, err, "snd.play");
    LoadResult r;
    const char* why = "";
    err = load_wav(path, r, &why);
    if (err != ESP_OK) {
        c.printf("%s: %s\n", path, why);
        return hwtest::Result::Fail;
    }
    c.printf("%s: %u Hz, %u-bit%s, %s, %u frames -> %u samples at %u Hz (%.2f s), loaded in %u ms\n", path,
             static_cast<unsigned>(r.info.rate), static_cast<unsigned>(r.info.bits),
             r.info.adpcm() ? " IMA ADPCM" : " PCM",
             r.info.channels == 1 ? "mono" : "stereo (downmixed)", static_cast<unsigned>(r.info.frames()),
             static_cast<unsigned>(r.len), static_cast<unsigned>(kRate),
             static_cast<double>(r.len) / static_cast<double>(kRate), static_cast<unsigned>(r.load_ms));
    return report(c, start_clip(r, 1.0f), "snd.play");
}

// Waits up to ms for id on the finished list. Other ids taken meanwhile are dropped (nothing else takes them yet).
bool wait_finished(uint32_t id, int64_t ms) {
    const int64_t end = esp_timer_get_time() + ms * 1000;
    while (esp_timer_get_time() < end) {
        uint32_t got[8];
        const size_t n = take_finished(got, 8);
        for (size_t i = 0; i < n; ++i)
            if (got[i] == id) return true;
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    return false;
}

// Each sound's end is reported, as the behaviour engine's "play and wait until done" needs: a clip played out, and a
// loop that goes on until stop_id() ends it.
hwtest::Result cmd_ids(hwtest::Context& c) {
    std::string joined;
    for (int i = 1; i <= c.nargs(); ++i) {
        if (i > 1) joined += ' ';
        joined += c.arg(i);
    }
    if (joined.empty()) {
        c.printf("usage: snd.ids <path>, a short sound, e.g. snd.ids /data/sounds/shot.wav\n");
        return hwtest::Result::Fail;
    }
    uint32_t old[32];
    while (take_finished(old, 32) > 0) {
    }
    int fails = 0;
    const char* why = "";
    uint32_t id = 0;
    int64_t t0 = esp_timer_get_time();
    esp_err_t err = play_file(joined.c_str(), 0.5f, &why, &id);
    if (err != ESP_OK) {
        c.printf("%s: %s\n", joined.c_str(), why);
        return hwtest::Result::Fail;
    }
    const int64_t loaded = esp_timer_get_time();
    const bool done = wait_finished(id, 30000);
    const int64_t played_ms = (esp_timer_get_time() - loaded) / 1000;
    c.printf("played id %u: %s after %lld ms (loading took %lld ms)\n", static_cast<unsigned>(id),
             done ? "reported done" : "NOT reported in 30 s", static_cast<long long>(played_ms),
             static_cast<long long>((loaded - t0) / 1000));
    fails += !done;
    if (!done) return hwtest::Result::Fail;

    uint32_t lid = 0;
    err = play_file(joined.c_str(), 0.5f, &why, &lid, true);
    if (err != ESP_OK) {
        c.printf("loop: %s\n", why);
        return hwtest::Result::Fail;
    }
    const int64_t wait_ms = played_ms * 2 + 300;
    const bool early = wait_finished(lid, wait_ms);
    c.printf("looped id %u: %s after %lld ms\n", static_cast<unsigned>(lid), early ? "ended by itself (wrong)" : "still playing",
             static_cast<long long>(wait_ms));
    fails += early;
    stop_id(lid);
    t0 = esp_timer_get_time();
    const bool stopped = wait_finished(lid, 500);
    c.printf("stop_id: %s in %lld ms\n", stopped ? "reported done" : "NOT reported in 500 ms",
             static_cast<long long>((esp_timer_get_time() - t0) / 1000));
    fails += !stopped;
    if (!stopped) stop();
    c.printf("%d check(s) failed\n", fails);
    return fails ? hwtest::Result::Fail : hwtest::Result::Pass;
}

hwtest::Result cmd_stop(hwtest::Context& c) {
    stop();
    c.printf("stopped\n");
    return hwtest::Result::Info;
}

hwtest::Result cmd_vol(hwtest::Context& c) {
    if (c.nargs() >= 1) {
        float v = c.arg_float(1, -1.0f);
        if (v < 0.0f || v > 1.0f) {
            c.printf("volume must be 0..1\n");
            return hwtest::Result::Fail;
        }
        set_volume(v);
    }
    c.printf("volume %.2f x ceiling %.2f = %.2f of full scale\n", static_cast<double>(volume()),
             static_cast<double>(kVolumeCeiling), static_cast<double>(volume() * kVolumeCeiling));
    return hwtest::Result::Info;
}

hwtest::Result cmd_amp(hwtest::Context& c) {
    long on = c.arg_int(1, -1);
    if (on != 0 && on != 1) {
        c.printf("usage: snd.amp <0|1>  (amplifier now %s)\n", g_amp_on ? "on" : "off");
        return hwtest::Result::Fail;
    }
    if (!g_ready) return report(c, ESP_ERR_INVALID_STATE, "snd.amp");
    if (on && g_paused) return report(c, ESP_ERR_INVALID_STATE, "snd.amp");
    Msg m = {};
    m.op = Op::Hold;
    m.flag = on == 1;
    if (!send(m)) return report(c, ESP_ERR_TIMEOUT, "snd.amp");
    vTaskDelay(pdMS_TO_TICKS(50));
    c.printf("amplifier %s%s\n", g_amp_on ? "on" : "off",
             on ? " and held on (I2S sending silence) until snd.amp 0" : "");
    return hwtest::Result::Info;
}

hwtest::Result cmd_test(hwtest::Context& c) {
    static const uint32_t kHz[3] = {440, 880, 1760};
    for (uint32_t hz : kHz) {
        esp_err_t err = tone(hz, 300, 0.5f);
        if (err != ESP_OK) return report(c, err, "snd.test");
        c.printf("tone %u Hz\n", static_cast<unsigned>(hz));
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    c.printf("ask: did you hear three short rising tones (440, 880, 1760 Hz), with no click, pop or hiss between "
             "them?\n");
    return hwtest::Result::Info;
}

// A canonical 44-byte header followed by the given sample bytes.
size_t make_wav(uint8_t* buf, uint16_t format, uint16_t channels, uint32_t rate, uint16_t bits, const void* samples,
                uint32_t sample_bytes) {
    auto put16 = [](uint8_t* p, uint16_t v) { p[0] = v & 0xFF; p[1] = v >> 8; };
    auto put32 = [](uint8_t* p, uint32_t v) {
        for (int i = 0; i < 4; ++i) p[i] = (v >> (8 * i)) & 0xFF;
    };
    uint16_t align = static_cast<uint16_t>(channels * bits / 8);
    memcpy(buf, "RIFF", 4);
    put32(buf + 4, 36 + sample_bytes);
    memcpy(buf + 8, "WAVEfmt ", 8);
    put32(buf + 16, 16);
    put16(buf + 20, format);
    put16(buf + 22, channels);
    put32(buf + 24, rate);
    put32(buf + 28, rate * align);
    put16(buf + 32, align);
    put16(buf + 34, bits);
    memcpy(buf + 36, "data", 4);
    put32(buf + 40, sample_bytes);
    memcpy(buf + 44, samples, sample_bytes);
    return 44 + sample_bytes;
}

hwtest::Result cmd_selfcheck(hwtest::Context& c) {
    int fails = 0;
    auto check = [&](bool ok, const char* what) {
        c.printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
        if (!ok) ++fails;
    };

    i2s_chan_info_t info = {};
    bool chan = g_tx && i2s_channel_get_info(g_tx, &info) == ESP_OK;
    check(chan, "I2S TX channel created");
    if (chan) {
        c.printf("       BCLK %u Hz (expected %u = 32 x %u)\n", static_cast<unsigned>(info.bclk_hz),
                 static_cast<unsigned>(kRate * 32), static_cast<unsigned>(kRate));
        uint32_t want = kRate * 32;
        uint32_t diff = info.bclk_hz > want ? info.bclk_hz - want : want - info.bclk_hz;
        check(diff <= want / 100, "BCLK within 1% of 32 x rate");
    }
    check(g_task != nullptr, "audio task running");

    uint8_t buf[64];
    wav::Info wi;
    // 16-bit stereo 44.1 kHz, 2 frames
    const int16_t st16[4] = {1000, 3000, -2000, -4000};
    size_t n = make_wav(buf, 1, 2, 44100, 16, st16, sizeof st16);
    bool ok = wav::parse_memory(buf, n, wi) == wav::Error::None && wi.channels == 2 && wi.bits == 16 &&
              wi.rate == 44100 && wi.frames() == 2 && wi.data_offset == 44;
    check(ok, "WAV parser: 16-bit stereo 44.1 kHz header");
    if (ok) {
        int16_t mono[2];
        wav::to_mono16(buf + wi.data_offset, 2, wi, mono);
        check(mono[0] == 2000 && mono[1] == -3000, "WAV stereo downmix (L+R)/2");
    }
    // 8-bit mono 8 kHz
    const uint8_t m8[3] = {128, 255, 0};
    n = make_wav(buf, 1, 1, 8000, 8, m8, sizeof m8);
    ok = wav::parse_memory(buf, n, wi) == wav::Error::None && wi.frames() == 3;
    check(ok, "WAV parser: 8-bit mono 8 kHz header");
    if (ok) {
        int16_t mono[3];
        wav::to_mono16(buf + wi.data_offset, 3, wi, mono);
        check(mono[0] == 0 && mono[1] == 127 * 256 && mono[2] == -128 * 256, "WAV 8-bit unsigned to 16-bit");
    }
    // IMA ADPCM, mono: one 8-byte block. Header: first sample 0, step index 0; then nibbles 7, 0, 15, 0, 0, 0, 0, 0
    // (worked by hand from the step table: 0, 11, 13, -12, -9, -6, -3, -1, 1).
    const uint8_t ima[8] = {0, 0, 0, 0, 0x07, 0x0F, 0, 0};
    n = make_wav(buf, 0x11, 1, 22050, 4, ima, sizeof ima);
    buf[32] = sizeof ima;  // block_align: one block
    ok = wav::parse_memory(buf, n, wi) == wav::Error::None && wi.adpcm() && wi.frames() == 9;
    check(ok, "WAV parser: IMA ADPCM mono header, 9 frames in an 8-byte block");
    if (ok) {
        const int16_t want[9] = {0, 11, 13, -12, -9, -6, -3, -1, 1};
        int16_t mono[9] = {};
        size_t k = wav::ima_decode_block(buf + wi.data_offset, wi.data_bytes, wi, mono, 9);
        check(k == 9 && memcmp(mono, want, sizeof want) == 0, "IMA ADPCM decodes a known block");
    }
    // Rejections, with their reasons
    n = make_wav(buf, 0x11, 1, 22050, 3, m8, 2);
    check(wav::parse_memory(buf, n, wi) == wav::Error::Bits, "WAV parser rejects 3-bit ADPCM");
    n = make_wav(buf, 3, 1, 22050, 32, st16, 8);
    check(wav::parse_memory(buf, n, wi) == wav::Error::Float, "WAV parser rejects float");
    n = make_wav(buf, 1, 1, 22050, 24, st16, 6);
    check(wav::parse_memory(buf, n, wi) == wav::Error::Bits, "WAV parser rejects 24-bit");
    n = make_wav(buf, 1, 4, 22050, 16, st16, 8);
    check(wav::parse_memory(buf, n, wi) == wav::Error::Channels, "WAV parser rejects 4 channels");
    n = make_wav(buf, 1, 1, 22050, 16, st16, 8);
    memcpy(buf, "RIFX", 4);
    check(wav::parse_memory(buf, n, wi) == wav::Error::NotRiff, "WAV parser rejects a non-RIFF file");
    n = make_wav(buf, 1, 1, 22050, 16, st16, 8);
    check(wav::parse_memory(buf, n - 2, wi) == wav::Error::None && wi.frames() == 3,
          "WAV parser clamps a data size larger than the file");

    // Resampler
    check(wav::resampled_length(1000, 44100, 22050) == 500, "resampler length 44.1 -> 22.05 kHz, 1000 -> 500");
    check(wav::resampled_length(800, 8000, 22050) == 2205, "resampler length 8 -> 22.05 kHz, 800 -> 2205");
    check(wav::resampled_length(441, 44100, 44100) == 441, "resampler length same rate");
    const int16_t ramp[4] = {0, 1000, 2000, 3000};
    int16_t up[8] = {};
    size_t got = wav::resample_linear(ramp, 4, 11025, up, 8, 22050);
    check(got == 8 && up[0] == 0 && up[1] >= 499 && up[1] <= 500 && up[2] == 1000 && up[6] == 3000,
          "resampler interpolates 11.025 -> 22.05 kHz");

    c.printf("%d check(s) failed\n", fails);
    return fails ? hwtest::Result::Fail : hwtest::Result::Pass;
}

void register_commands() {
    hwtest::add({"snd.tone", "[hz] [ms] [vol]", "Play a sine tone (default 1000 Hz, 500 ms, 0.5)", cmd_tone,
                 hwtest::kInteractive});
    hwtest::add({"snd.sweep", "[from] [to] [ms]", "Glide a tone from low to high (speaker rattles, dropouts)",
                 cmd_sweep, hwtest::kInteractive});
    hwtest::add({"snd.play", "<path>", "Load a WAV file into PSRAM and play it", cmd_play, hwtest::kNone});
    hwtest::add({"snd.stop", "", "Fade out every sound", cmd_stop, hwtest::kNone});
    hwtest::add({"snd.ids", "<path>", "Play a short file, then loop it: checks each sound's end is reported", cmd_ids,
                 hwtest::kNone});
    hwtest::add({"snd.vol", "[0..1]", "Show or set the master volume (times the firmware ceiling)", cmd_vol,
                 hwtest::kNone});
    hwtest::add({"snd.amp", "<0|1>", "Hold the amplifier on with I2S silence (1), or turn it off now (0)", cmd_amp,
                 hwtest::kNone});
    hwtest::add({"snd.test", "", "Three rising tones; asks whether they were clean", cmd_test,
                 hwtest::kInteractive});
    hwtest::add({"snd.selfcheck", "", "I2S channel, WAV parser and resampler checks (no listening)", cmd_selfcheck,
                 hwtest::kAuto});
    hwtest::add_status("audio", status);
}

}  // namespace

// ---- Public API ----

esp_err_t init() {
    if (g_ready) return ESP_OK;

    // AMP_SD low first: amplifier off until I2S runs.
    gpio_config_t io = {};
    io.pin_bit_mask = 1ULL << pins::AMP_SD;
    io.mode = GPIO_MODE_OUTPUT;
    gpio_set_level(pins::AMP_SD, 0);
    esp_err_t err = gpio_config(&io);
    gpio_set_level(pins::AMP_SD, 0);

    static bool registered = false;
    if (!registered) {
        registered = true;
        register_commands();
        flash_pause::add_hook(on_flash_pause);
    }
    if (err != ESP_OK) return err;

    for (int i = 0; i < 257; ++i)
        g_sine[i] = static_cast<int16_t>(lrintf(32767.0f * sinf(6.28318530718f * static_cast<float>(i) / 256.0f)));

    if (!g_q) g_q = xQueueCreate(8, sizeof(Msg));
    if (!g_started) g_started = xSemaphoreCreateBinary();
    if (!g_pause_done) g_pause_done = xSemaphoreCreateBinary();
    if (!g_off_done) g_off_done = xSemaphoreCreateBinary();
    if (!g_api) g_api = xSemaphoreCreateMutex();
    if (!g_finished) g_finished = xQueueCreate(32, sizeof(uint32_t));
    if (!g_q || !g_started || !g_pause_done || !g_off_done || !g_api || !g_finished) return ESP_ERR_NO_MEM;

    // The task creates the I2S channel, so the I2S interrupt is allocated on core 1 with it.
    if (xTaskCreatePinnedToCore(audio_task, "audio", kTaskStack, nullptr, CONFIG_NERF_AUDIO_TASK_PRIORITY, &g_task,
                                kTaskCore) != pdPASS) {
        g_task = nullptr;
        return ESP_ERR_NO_MEM;
    }
    if (xSemaphoreTake(g_started, pdMS_TO_TICKS(1000)) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (g_start_err != ESP_OK) {
        g_task = nullptr;  // the task deleted itself
        ESP_LOGE(TAG, "I2S channel: %s", esp_err_to_name(g_start_err));
        return g_start_err;
    }
    g_ready = true;
    ESP_LOGI(TAG, "I2S %u Hz, BCLK %u Hz, %d x %d-frame DMA buffers (%.2f ms each), amp off after %d ms",
             static_cast<unsigned>(kRate), static_cast<unsigned>(g_bclk_hz.load()), kDescs, kFrames,
             static_cast<double>(kFrames) * 1000.0 / kRate, CONFIG_NERF_AUDIO_IDLE_OFF_MS);
    return ESP_OK;
}

esp_err_t tone(uint32_t hz, uint32_t ms, float volume) { return sweep(hz, hz, ms, volume); }

esp_err_t sweep(uint32_t hz_from, uint32_t hz_to, uint32_t ms, float volume) {
    esp_err_t err = check_can_play();
    if (err != ESP_OK) return err;
    if (!hz_ok(hz_from) || !hz_ok(hz_to) || ms < 1 || ms > 60000) return ESP_ERR_INVALID_ARG;
    Msg m = {};
    m.op = Op::Tone;
    m.gain = q15(volume);
    m.len = static_cast<uint32_t>(static_cast<uint64_t>(ms) * kRate / 1000);
    if (m.len == 0) m.len = 1;
    m.inc = phase_inc(static_cast<float>(hz_from));
    m.inc_mul = 1.0f;
    if (hz_to != hz_from) {
        const float blocks = static_cast<float>(m.len) / static_cast<float>(kFrames);
        m.inc_mul = powf(static_cast<float>(hz_to) / static_cast<float>(hz_from), 1.0f / blocks);
    }
    return send(m) ? ESP_OK : ESP_ERR_TIMEOUT;
}

uint32_t new_id() {
    uint32_t n = g_next_id.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n == 0) n = g_next_id.fetch_add(1, std::memory_order_relaxed) + 1;  // 0 is "none"
    return n;
}

esp_err_t play_file_as(uint32_t id, const char* path, float volume, bool loop, const char** reason) {
    const char* why = "";
    esp_err_t err = check_can_play();
    if (err != ESP_OK) {
        why = g_paused ? "sound is paused while the flash is written" : "audio not started";
    } else if (!path || !id) {
        err = ESP_ERR_INVALID_ARG;
        why = path ? "no id" : "no path";
    } else {
        LoadResult r;
        err = load_wav(path, r, &why);
        if (err == ESP_OK) {
            err = start_clip(r, volume, id, loop);
            if (err != ESP_OK) why = "audio task busy";
        }
    }
    if (err != ESP_OK) ESP_LOGW(TAG, "play %s: %s", path ? path : "(null)", why);
    if (reason) *reason = why;
    return err;
}

esp_err_t play_file(const char* path, float volume, const char** reason, uint32_t* id, bool loop) {
    const uint32_t n = new_id();
    esp_err_t err = play_file_as(n, path, volume, loop, reason);
    if (id) *id = err == ESP_OK ? n : 0;
    return err;
}

esp_err_t load_clip(const char* path, Clip** out, const char** reason) {
    const char* why = "";
    *out = nullptr;
    LoadResult r;
    esp_err_t err = path ? load_wav(path, r, &why) : ESP_ERR_INVALID_ARG;
    if (err == ESP_OK) {
        auto* c = new (std::nothrow) Clip;
        if (!c) {
            heap_caps_free(r.data);
            err = ESP_ERR_NO_MEM;
            why = "out of memory";
        } else {
            c->data = r.data;
            c->len = r.len;
            *out = c;
        }
    }
    if (reason) *reason = why;
    return err;
}

void release_clip(Clip* c) {
    if (c) drop_samples(c->data, c);
}

size_t clip_bytes(const Clip* c) { return c ? c->len * sizeof(int16_t) : 0; }
uint32_t clip_ms(const Clip* c) { return c ? static_cast<uint32_t>(static_cast<uint64_t>(c->len) * 1000 / kRate) : 0; }

esp_err_t play_clip(Clip* c, float volume, uint32_t id, bool loop) {
    esp_err_t err = check_can_play();
    if (err != ESP_OK) return err;
    if (!c || !id) return ESP_ERR_INVALID_ARG;
    c->refs.fetch_add(1);
    Msg m = {};
    m.op = Op::Clip;
    m.gain = q15(volume);
    m.len = c->len;
    m.data = c->data;
    m.clip = c;
    m.id = id;
    m.flag = loop;
    if (!send(m)) {
        drop_samples(c->data, c);
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

void stop() {
    Msg m = {};
    m.op = Op::Stop;
    send(m);
}

void stop_id(uint32_t id) {
    if (!id) return;
    Msg m = {};
    m.op = Op::StopId;
    m.id = id;
    send(m);
}

size_t take_finished(uint32_t* out, size_t max) {
    size_t n = 0;
    while (g_finished && n < max && xQueueReceive(g_finished, &out[n], 0) == pdTRUE) ++n;
    return n;
}

void set_file_access(FileAccess fa) { g_file_access = fa; }

void set_volume(float v) {
    if (!(v >= 0.0f)) v = 0.0f;
    if (v > 1.0f) v = 1.0f;
    g_volume.store(v, std::memory_order_relaxed);
}

float volume() { return g_volume.load(std::memory_order_relaxed); }

bool playing() { return g_active.load(std::memory_order_relaxed) > 0; }

void beep() { tone(2000, 60, 0.5f); }

void off() {
    if (!g_ready) {
        gpio_set_level(pins::AMP_SD, 0);
        return;
    }
    xSemaphoreTake(g_api, portMAX_DELAY);
    xSemaphoreTake(g_off_done, 0);
    Msg m = {};
    m.op = Op::Off;
    m.done = g_off_done;
    bool ok = send(m, pdMS_TO_TICKS(50)) && xSemaphoreTake(g_off_done, pdMS_TO_TICKS(100)) == pdTRUE;
    xSemaphoreGive(g_api);
    if (!ok) {
        ESP_LOGW(TAG, "off: audio task did not answer; forcing AMP_SD low");
        gpio_set_level(pins::AMP_SD, 0);
    }
}

uint32_t sample_rate() { return kRate; }

}  // namespace audio

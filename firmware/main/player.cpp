// The behaviour engine on the board. See player.h.
//
// Tasks and locks:
//   - g_mx guards the engine, the sink's sound table and the trace. The engine task holds it for each step; console
//     commands and the link's requests take it for theirs. Nothing that waits for the drive runs under it.
//   - The loader task loads sounds that were not preloaded (audio::play_file_as, which may wait for the drive) and does
//     the reloads asked for by the file listener and the drive coming back. g_load_mx makes reloads one at a time.
//   - A reload builds the new profile and its sounds away from the engine, then swaps them in under g_mx with
//     Engine::set_profile, which keeps variables that still fit.
#include "player.h"

#include <strings.h>
#include <sys/stat.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "audio/audio.h"
#include "engine/engine.h"
#include "engine/trace.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "imu/imu.h"
#include "inputs/inputs.h"
#include "leds/leds.h"
#include "link/link.h"
#include "nerf_core/hwtest.h"
#include "nerf_core/json.h"
#include "power/power.h"
#include "sdkconfig.h"
#include "storage/storage.h"

namespace player {
namespace {

using engine::Button;
using engine::ButtonEvent;

const char* TAG = "player";

constexpr long kMaxJsonBytes = 256 * 1024;
constexpr size_t kPreloadMax = 4u * 1024 * 1024;  // PSRAM for preloaded sounds, at most
constexpr size_t kKeepFree = 1024 * 1024;          // and leave this much PSRAM free for the rest
constexpr int kLogIssues = 12;                      // problems written to system/log.txt per load
constexpr int64_t kStepMs = 10;                     // the engine task's longest sleep
constexpr int64_t kFrameMs = 20;                    // LED frames from the engine: 50 Hz (the driver sends at 100 Hz)
constexpr int64_t kReloadDelayMs = 400;             // after a saved file, for the rest of a batch to arrive
constexpr int64_t kTraceEveryMs = 100;              // trace events at most 10 a second
constexpr int64_t kTraceBusyMs = 500;               // and 2 a second while files are being sent
constexpr size_t kTraceRecsPerEvent = 24;
constexpr uint32_t kLoaderStack = 16384;            // reading a profile recurses (see reload_here)
constexpr int64_t kRemoteOffMs = 300;               // power.off with no profile: time for the reply to go out
constexpr int64_t kRemoteOffProfileMs = 2500;       // with one: its shutdown blocks have 1.5 s; off by then anyway

int64_t now_ms() { return esp_timer_get_time() / 1000; }

// While one exists, malloc() takes PSRAM first even for small blocks. A profile's JSON tree and blocks are thousands of
// small allocations (the 9 KB rifle profile needs well over 100 KB while it is read): they go to PSRAM, and internal
// RAM stays for the drivers (Bluetooth, USB, the flash driver's read buffer). Global: held only while a profile is read
// and swapped in.
class ExtMem {
public:
    ExtMem() { heap_caps_malloc_extmem_enable(0); }
    ~ExtMem() { heap_caps_malloc_extmem_enable(CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL); }
    ExtMem(const ExtMem&) = delete;
    ExtMem& operator=(const ExtMem&) = delete;
};

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return s;
}

// ---- What a load gives: the profile, the board, the sounds ----

struct Sound {
    std::string path;            // full path under /data, or empty: no such file
    audio::Clip* clip = nullptr; // preloaded, or nullptr: loaded when it plays
    long size = 0;
    long mtime = 0;
};

struct Loaded {
    bool ok = false;           // a profile was read (it may still have problems)
    std::string name;          // config.json "profile"
    std::string state;         // "ok", "no profile", "missing", or why it could not be read
    engine::BoardConfig board;
    engine::Profile profile;
    std::vector<engine::Issue> issues;
    std::map<std::string, Sound> sounds;  // by the name in the profile, lower case
    size_t preload_bytes = 0;
    int preloaded = 0, missing = 0, too_big = 0;
    uint32_t load_ms = 0;
    std::string reason;
};

void release_sounds(std::map<std::string, Sound>& m) {
    for (auto& kv : m) {
        audio::release_clip(kv.second.clip);
        kv.second.clip = nullptr;
    }
    m.clear();
}

bool read_text(const std::string& path, std::string& out, std::string& why) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) {
        why = "missing";
        return false;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0 || n > kMaxJsonBytes) {
        fclose(f);
        why = "larger than 256 KB";
        return false;
    }
    out.resize(static_cast<size_t>(n));
    const size_t got = n ? fread(&out[0], 1, out.size(), f) : 0;
    fclose(f);
    if (got != out.size()) {
        why = "read error";
        return false;
    }
    return true;
}

void collect_files(const std::vector<engine::Block>& list, std::vector<std::string>& out) {
    for (const auto& b : list) {
        for (const auto& f : b.files) out.push_back(f);
        collect_files(b.body, out);
        collect_files(b.other, out);
        for (const auto& br : b.branches) collect_files(br, out);
    }
}

std::vector<std::string> profile_sounds(const engine::Profile& p) {
    std::vector<std::string> all;
    for (const auto& pg : p.pages) {
        collect_files(pg.blocks, all);
        collect_files(pg.stopped, all);
    }
    std::vector<std::string> out;
    for (auto& f : all) {
        bool seen = false;
        for (const auto& o : out) seen = seen || strcasecmp(o.c_str(), f.c_str()) == 0;
        if (!seen) out.push_back(f);
    }
    return out;
}

bool stat_file(const std::string& path, long& size, long& mtime) {
    struct stat st;
    if (stat(path.c_str(), &st) != 0 || S_ISDIR(st.st_mode)) return false;
    size = static_cast<long>(st.st_size);
    mtime = static_cast<long>(st.st_mtime);
    return true;
}

// Reads config.json, the profile and its sounds. The caller holds the drive. old: sounds already in memory, reused
// when the file is the same (path, size and time); the rest of old is left for the caller to release.
void load(Loaded& L, std::map<std::string, Sound>& old) {
    const int64_t t0 = esp_timer_get_time();
    const std::string base = storage::base_path();
    std::string text, why;
    engine::Value cfg;
    engine::ParseError pe;
    if (read_text(base + "/config.json", text, why)) {
        if (engine::parse_json(text, cfg, &pe)) engine::load_board_config(cfg, L.board, L.issues);
        else L.issues.push_back({engine::Level::Error, "config.json", pe.to_string()});
    } else if (why != "missing") {
        L.issues.push_back({engine::Level::Error, "config.json", why});
    }
    L.name = cfg["profile"].as_string();
    if (L.name.empty()) {
        L.state = "no profile";
        return;
    }
    if (L.name.find('/') != std::string::npos || L.name.find('\\') != std::string::npos || L.name == ".." ||
        L.name.find(':') != std::string::npos) {
        L.state = "bad profile name";
        L.issues.push_back({engine::Level::Error, "config.json profile", "should be a folder name under profiles/"});
        return;
    }
    const std::string dir = base + "/profiles/" + L.name;
    if (!read_text(dir + "/profile.json", text, why)) {
        L.state = why;
        L.issues.push_back({engine::Level::Error, "profiles/" + L.name + "/profile.json", why});
        return;
    }
    if (!engine::load_profile(text, L.profile, L.issues)) {
        L.state = "not valid JSON";
        return;
    }
    engine::check_profile_on_board(L.profile, L.board, L.issues);
    L.ok = true;
    L.state = "ok";

    // Sounds: the profile's folder first, then the shared sounds/ folder. In memory while they fit.
    size_t free_ps = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    size_t budget = free_ps > kKeepFree ? std::min(kPreloadMax, free_ps - kKeepFree) : 0;
    for (const auto& name : profile_sounds(L.profile)) {
        Sound s;
        long size = 0, mtime = 0;
        for (const std::string& d : {dir, base + "/sounds"}) {
            if (stat_file(d + "/" + name, size, mtime)) {
                s.path = d + "/" + name;
                break;
            }
        }
        const std::string key = lower(name);
        if (s.path.empty()) {
            ++L.missing;
            L.issues.push_back({engine::Level::Warning, "sound " + name, "no such file in profiles/" + L.name + "/ or sounds/"});
            L.sounds[key] = s;
            continue;
        }
        s.size = size;
        s.mtime = mtime;
        auto it = old.find(key);
        if (it != old.end() && it->second.clip && it->second.path == s.path && it->second.size == size &&
            it->second.mtime == mtime) {
            s.clip = it->second.clip;  // the same file: keep it
            it->second.clip = nullptr;
        } else if (static_cast<size_t>(size) <= budget) {  // the WAV's size is near what it takes at 22050 Hz mono
            const char* reason = "";
            if (audio::load_clip(s.path.c_str(), &s.clip, &reason) != ESP_OK) {
                L.issues.push_back({engine::Level::Warning, "sound " + name, reason});
                s.clip = nullptr;
            }
        } else {
            ++L.too_big;
        }
        if (s.clip) {
            const size_t b = audio::clip_bytes(s.clip);
            budget = budget > b ? budget - b : 0;
            L.preload_bytes += b;
            ++L.preloaded;
        }
        L.sounds[key] = s;
    }
    L.load_ms = static_cast<uint32_t>((esp_timer_get_time() - t0) / 1000);
}

void log_load(const Loaded& L) {
    const int errors = engine::count_errors(L.issues);
    const int warnings = static_cast<int>(L.issues.size()) - errors;
    if (!L.ok) {
        storage::log("engine (%s): %s%s%s; nothing runs", L.reason.c_str(), L.name.empty() ? "" : "profile ",
                     L.name.c_str(), L.name.empty() ? "config.json names no profile" : (" " + L.state).c_str());
    } else {
        storage::log("engine (%s): profile %s: %d page(s), %u sound(s), %d in memory (%u KB), %d missing%s; %d error(s), "
                     "%d warning(s); %u ms",
                     L.reason.c_str(), L.name.c_str(), static_cast<int>(L.profile.pages.size()),
                     static_cast<unsigned>(L.sounds.size()), L.preloaded, static_cast<unsigned>(L.preload_bytes / 1024),
                     L.missing, L.too_big ? ", some loaded when played" : "", errors, warnings,
                     static_cast<unsigned>(L.load_ms));
    }
    // Each problem once: a Live edit reloads every second or so, and the same list each time would fill the log.
    static std::string last;
    std::string all;
    for (const auto& i : L.issues) all += i.where + '\n' + i.msg + '\n';
    if (all == last) {
        if (!L.issues.empty()) storage::log("engine:   the same problems as before (eng.status lists them)");
        return;
    }
    last = all;
    int n = 0;
    for (const auto& i : L.issues) {
        if (n++ == kLogIssues) {
            storage::log("engine:   and %d more", static_cast<int>(L.issues.size()) - kLogIssues);
            break;
        }
        storage::log("engine:   %s %s: %s", i.level == engine::Level::Error ? "error" : "warning", i.where.c_str(),
                     i.msg.c_str());
    }
}

// ---- The engine's outputs ----

struct Active {
    uint32_t id;
    std::string channel, file;  // file lower case
};

struct ReloadReq;
struct LoadJob {
    enum Kind : uint8_t { Play, Reload } kind;
    uint32_t id;
    float gain;
    bool loop;
    ReloadReq* req;  // Reload: run it now and signal, or nullptr: only wake (a debounced reload is due)
    char path[160];
};

QueueHandle_t g_jobs = nullptr;
std::mutex g_mx;           // the engine, the sink, the trace, g_cur
std::mutex g_load_mx;      // one reload at a time
engine::Trace g_trace(64);
bool g_trace_on = false;   // g_mx

std::unique_ptr<Loaded> g_cur;  // g_mx: what runs
std::atomic<bool> g_off{false};          // shutdown hook ran: no more sounds or frames
std::atomic<bool> g_off_request{false};  // the profile turned the board off
std::atomic<bool> g_remote_off{false};   // power.off from the link: the turn-off is the web page's (reason Remote)
std::atomic<int64_t> g_remote_off_at{-1};  // and the board turns off by then at the latest, profile or not
std::atomic<int64_t> g_reload_at{-1};    // a reload is due then (file listener, drive back)
std::atomic<bool> g_reload_all{false};   // and every sound is read again
std::atomic<const char*> g_reload_reason{"file"};
std::atomic<uint32_t> g_reloads{0};

struct BoardSink : engine::Sink {
    std::vector<Active> active;     // sounds playing (or loading), for stops and channels
    std::vector<uint32_t> failed;   // ids that will never play: reported to the engine as done
    std::vector<uint32_t> cancelled;  // queued for the loader, then stopped
    engine::ButtonFsm* fsm = nullptr;

    uint32_t play(int64_t t, const engine::SoundCmd& c) override {
        if (g_off) return 0;
        uint32_t id = 0;
        const Sound* s = nullptr;
        if (g_cur) {
            auto it = g_cur->sounds.find(lower(c.file));
            if (it != g_cur->sounds.end() && !it->second.path.empty()) s = &it->second;
        }
        if (s) {
            if (!c.channel.empty()) stop_where([&](const Active& a) { return a.channel == c.channel; });
            id = audio::new_id();
            if (s->clip) {
                if (audio::play_clip(s->clip, c.gain, id, c.loop) != ESP_OK) id = 0;
            } else {
                LoadJob j = {};
                j.kind = LoadJob::Play;
                j.id = id;
                j.gain = c.gain;
                j.loop = c.loop;
                snprintf(j.path, sizeof j.path, "%s", s->path.c_str());
                if (!g_jobs || xQueueSend(g_jobs, &j, 0) != pdTRUE) id = 0;
            }
            if (id) active.push_back({id, c.channel, lower(c.file)});
        }
        if (g_trace_on) g_trace.sound(t, c.file, id);
        return id;
    }
    template <typename F>
    void stop_where(F match) {
        for (size_t i = active.size(); i-- > 0;) {
            if (!match(active[i])) continue;
            audio::stop_id(active[i].id);
            cancelled.push_back(active[i].id);  // if it is still waiting for the loader
            if (cancelled.size() > 32) cancelled.erase(cancelled.begin());
            active.erase(active.begin() + static_cast<long>(i));
        }
    }
    void stop(int64_t, const std::string& target) override {
        const std::string lt = lower(target);
        stop_where([&](const Active& a) { return lt == "all" || a.channel == target || a.file == lt; });
    }
    void power_off(int64_t) override { g_off_request = true; }
    void event(int64_t t, const std::string& name, const std::vector<int>&) override {
        if (g_trace_on) g_trace.event(t, name);
    }
    void page(int64_t t, int page, engine::PageEvent e) override;
    void timing(const engine::Timing& tm) override {
        if (fsm)
            for (int b = 0; b < 2; ++b) fsm[b].set_timing(tm);
    }
    void start(int64_t t, int i, bool ok) override;
    void var(int64_t t, int i, int32_t v) override;
};

BoardSink g_sink;
engine::Engine g_eng(g_sink);
engine::ButtonFsm g_fsm[2];
std::vector<uint8_t> g_rgb;  // g_mx: the last frame drawn
bool g_running = false;      // g_mx: start() ran

void BoardSink::page(int64_t t, int page, engine::PageEvent e) {
    if (g_trace_on) g_trace.page(t, g_eng.profile(), page, e);
}
void BoardSink::start(int64_t t, int i, bool ok) {
    if (g_trace_on) g_trace.start(t, g_eng.profile(), i, ok);
}
void BoardSink::var(int64_t t, int i, int32_t v) {
    if (g_trace_on) g_trace.var(t, g_eng.profile(), i, v);
}

// config.json leds type, count and order to LED chain 1. Left out, the type is the build's (NERF_LED_TYPE) and the
// order the chip's usual one. Only a change reaches the driver, since a change turns the LEDs off for a moment.
void apply_led_chain(const engine::BoardConfig& b) {
#if CONFIG_NERF_LED_TYPE_WS2812
    leds::Type type = leds::Type::WS2812B;
#else
    leds::Type type = leds::Type::APA102;
#endif
    if (!b.led_type.empty() && !leds::parse_type(b.led_type.c_str(), &type)) {
        ESP_LOGW(TAG, "LED type %s unknown to the driver; keeping the build's", b.led_type.c_str());
    }
    const uint16_t count = static_cast<uint16_t>(std::clamp(b.led_count, 0, 300));
    const leds::TypeInfo& ti = leds::type_info(type);
    std::string want_order = b.led_order.empty() ? std::string(ti.default_order) : b.led_order;
    if (ti.channels == 4 && want_order.size() == 3) want_order += 'W';  // as the driver reads it
    const leds::Status s = leds::status();
    if (s.type == type && s.count == count && want_order == s.order) return;
    const esp_err_t err = leds::set_chain(0, type, count, b.led_order.empty() ? nullptr : b.led_order.c_str());
    if (err == ESP_OK)
        ESP_LOGI(TAG, "LEDs: %s, %u, %s", ti.name, static_cast<unsigned>(count), want_order.c_str());
    else
        ESP_LOGW(TAG, "LEDs: %s, %u, %s refused: %s", ti.name, static_cast<unsigned>(count), want_order.c_str(),
                 esp_err_to_name(err));
}

// Swaps a load in. g_mx held.
void apply(std::unique_ptr<Loaded> L) {
    std::unique_ptr<Loaded> old = std::move(g_cur);
    g_cur = std::move(L);
    g_eng.set_board(g_cur->board);
    g_eng.set_profile(g_cur->ok ? g_cur->profile : engine::Profile());
    g_cur->profile = engine::Profile();  // the engine has its own copy
    g_rgb.assign(static_cast<size_t>(g_cur->board.led_count) * 3, 0);
    apply_led_chain(g_cur->board);
    leds::set_max_ma(g_cur->board.max_ma);
    leds::set_current_model(g_cur->board.ma_per_channel, g_cur->board.idle_ua_per_led);
    if (old) release_sounds(old->sounds);  // a voice still playing one keeps its own reference
    ++g_reloads;
}

// Loads and applies. Only in the loader task: reading a profile goes deep (the JSON tree, then the blocks inside blocks)
// and needs a larger stack than the console, link or main tasks have. borrow: take the drive from the PC.
bool reload_here(const char* reason, bool borrow, bool all, std::string* summary = nullptr) {
    std::lock_guard<std::mutex> lock(g_load_mx);
    ExtMem ext;
    std::unique_ptr<Loaded> L(new Loaded);
    L->reason = reason;
    std::map<std::string, Sound> old;
    {
        // The sounds in memory now, to keep those whose file has not changed (moved back after the load).
        std::lock_guard<std::mutex> l(g_mx);
        if (g_cur && !all)
            for (auto& kv : g_cur->sounds)
                if (kv.second.clip) old[kv.first] = kv.second;
    }
    {
        storage::Access a(borrow ? storage::Access::kBorrow : storage::Access::kNoBorrow, borrow ? 3000 : 500);
        if (!a.ok()) {
            ESP_LOGI(TAG, "reload (%s): the PC has the drive; later", reason);
            if (summary) *summary = "the drive is busy (the PC has it)";
            return false;
        }
        // The clips in old belong to g_cur: load() takes over the ones it keeps; mark them so they are not freed twice.
        load(*L, old);
    }
    log_load(*L);
    std::string s = L->ok ? "profile " + L->name + ": " + std::to_string(L->preloaded) + " of " +
                                std::to_string(L->sounds.size()) + " sounds in memory, " +
                                std::to_string(engine::count_errors(L->issues)) + " error(s)"
                          : (L->name.empty() ? std::string("config.json names no profile") : "profile " + L->name + ": " + L->state);
    {
        std::lock_guard<std::mutex> l(g_mx);
        // Clips load() kept moved to L (and are nullptr in old); the old load must not release them: clear them there.
        if (g_cur)
            for (auto& kv : g_cur->sounds) {
                auto it = old.find(kv.first);
                if (it != old.end() && it->second.clip == nullptr) kv.second.clip = nullptr;
            }
        apply(std::move(L));
        if (g_running) g_eng.advance(now_ms());
    }
    ESP_LOGI(TAG, "reload (%s): %s", reason, s.c_str());
    if (summary) *summary = s;
    return true;
}

struct ReloadReq {
    const char* reason;
    bool borrow, all;
    std::string summary;
    bool ok = false;
    SemaphoreHandle_t done;
};

TaskHandle_t g_loader = nullptr;

// Any task but the engine task: has the loader do the reload, and waits for it.
bool reload(const char* reason, bool borrow, bool all, std::string* summary = nullptr) {
    if (xTaskGetCurrentTaskHandle() == g_loader) return reload_here(reason, borrow, all, summary);
    ReloadReq q;
    q.reason = reason;
    q.borrow = borrow;
    q.all = all;
    q.done = xSemaphoreCreateBinary();
    LoadJob j = {};
    j.kind = LoadJob::Reload;
    j.req = &q;
    if (!q.done || !g_jobs || xQueueSend(g_jobs, &j, pdMS_TO_TICKS(2000)) != pdTRUE) {
        if (q.done) vSemaphoreDelete(q.done);
        if (summary) *summary = "the loader is busy";
        return false;
    }
    xSemaphoreTake(q.done, portMAX_DELAY);  // the loader always answers; q lives on this stack until then
    vSemaphoreDelete(q.done);
    if (summary) *summary = q.summary;
    return q.ok;
}

// ---- The engine task ----

struct Edge {
    uint8_t button;  // 0 trigger, 1 side
    bool down;
    uint32_t t;
};
QueueHandle_t g_edges = nullptr;
TaskHandle_t g_task = nullptr;

void on_input(const inputs::Event& e) {
    if (e.type != inputs::EventType::Press && e.type != inputs::EventType::Release) return;
    if (e.button == inputs::Button::Boot) return;
    Edge x{static_cast<uint8_t>(e.button == inputs::Button::Trigger ? 0 : 1), e.type == inputs::EventType::Press, e.time_ms};
    if (g_edges) xQueueSend(g_edges, &x, 0);
    if (g_task) xTaskNotifyGive(g_task);
}

void emit(int b, ButtonEvent e, int64_t t, uint32_t held, uint16_t rep) {
    g_eng.button(b == 0 ? Button::Trigger : Button::Side, e, t, held, rep);
}

void engine_task(void*) {
    uint32_t imu_cursor = imu::stored();
    int64_t last_imu_us = 0, last_imu_ms = 0, next_frame = 0, next_power = 0;
    bool usb = power::usb_present();
    imu::Sample samples[16];
    for (;;) {
        const int64_t now = now_ms();
        int64_t due = -1;
        if (!g_off) {
            std::lock_guard<std::mutex> l(g_mx);
            Edge e;
            while (xQueueReceive(g_edges, &e, 0) == pdTRUE) {
                const int b = e.button;
                g_fsm[b].set(e.down, std::min<int64_t>(e.t, now),
                             [b](ButtonEvent ev, int64_t t, uint32_t held, uint16_t rep) { emit(b, ev, t, held, rep); });
            }
            for (int b = 0; b < 2; ++b)
                g_fsm[b].tick(now, [b](ButtonEvent ev, int64_t t, uint32_t held, uint16_t rep) { emit(b, ev, t, held, rep); });

            // Every motion sample, in order, with its own time.
            uint32_t lost = 0;
            size_t n;
            while ((n = imu::since(imu_cursor, samples, 16, &lost)) > 0) {
                for (size_t i = 0; i < n; ++i) {
                    const imu::Sample& s = samples[i];
                    float dt = last_imu_us ? static_cast<float>(s.t_us - last_imu_us) / 1e6f : 0.005f;
                    if (!(dt > 0.0f) || dt > 0.05f) dt = 0.005f;
                    last_imu_us = s.t_us;
                    const int64_t t = std::max(last_imu_ms, std::min<int64_t>(s.t_us / 1000, now));
                    last_imu_ms = t;
                    const float a[3] = {s.ax, s.ay, s.az}, g[3] = {s.gx, s.gy, s.gz};
                    g_eng.motion_sample(t, a, g, dt);
                }
                if (n < 16) break;
            }

            // Sounds that ended, and sounds that never started (the loader could not load them).
            uint32_t ids[16];
            size_t k;
            while ((k = audio::take_finished(ids, 16)) > 0) {
                for (size_t i = 0; i < k; ++i) {
                    auto& act = g_sink.active;
                    act.erase(std::remove_if(act.begin(), act.end(), [&](const Active& a) { return a.id == ids[i]; }), act.end());
                    if (g_trace_on) g_trace.done(now, ids[i]);
                    g_eng.sound_done(ids[i], now);
                }
                if (k < 16) break;
            }
            for (uint32_t id : g_sink.failed) {
                auto& act = g_sink.active;
                act.erase(std::remove_if(act.begin(), act.end(), [&](const Active& a) { return a.id == id; }), act.end());
                if (g_trace_on) g_trace.done(now, id);
                g_eng.sound_done(id, now);
            }
            g_sink.failed.clear();

            if (now >= next_power) {
                next_power = now + 500;
                const bool u = power::usb_present();
                if (u != usb) {
                    usb = u;
                    g_eng.set_usb(u, now);
                }
                const int mv = power::battery_mv();
                if (mv > 2500 && power::battery_level() != power::Battery::Unknown)
                    g_eng.set_battery(static_cast<float>(mv) / 1000.0f, now);
            }

            g_eng.advance(now);
            if (now >= next_frame && !g_rgb.empty()) {
                next_frame = now + kFrameMs;
                g_eng.render(now, g_rgb.data());
                leds::set_engine_frame(g_rgb.data(), static_cast<uint16_t>(g_rgb.size() / 3));
            }
            due = g_eng.next_due();
            for (int b = 0; b < 2; ++b) {
                const int64_t d = g_fsm[b].next_due();
                if (d >= 0 && (due < 0 || d < due)) due = d;
            }
        }
        const int64_t remote_at = g_remote_off_at.load();
        const bool remote_due = remote_at >= 0 && now_ms() >= remote_at;
        if ((g_off_request.exchange(false) || remote_due) && !g_off) {
            const bool remote = g_remote_off.load();
            storage::log(remote ? "engine: turned off from the web page" : "engine: the profile turned the board off");
            power::shutdown(remote ? power::OffReason::Remote : power::OffReason::Profile);  // never returns
        }
        // Sleep until something is due, at most kStepMs (motion and sounds), or a button wakes it.
        int64_t wait = kStepMs;
        if (due >= 0) wait = std::max<int64_t>(1, std::min<int64_t>(wait, due - now_ms()));
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait));
    }
}

// The loader: sounds not in memory, and reloads.
void loader_task(void*) {
    LoadJob j;
    for (;;) {
        const int64_t at = g_reload_at.load();
        TickType_t wait = portMAX_DELAY;
        if (at >= 0) wait = pdMS_TO_TICKS(std::max<int64_t>(1, at - now_ms()));
        if (xQueueReceive(g_jobs, &j, wait) == pdTRUE) {
            if (j.kind == LoadJob::Play) {
                bool cancelled = false;
                {
                    std::lock_guard<std::mutex> l(g_mx);
                    auto& c = g_sink.cancelled;
                    cancelled = std::find(c.begin(), c.end(), j.id) != c.end() || g_off;
                }
                const char* why = "stopped before it loaded";
                if (cancelled || audio::play_file_as(j.id, j.path, j.gain, j.loop, &why) != ESP_OK) {
                    if (!cancelled) storage::log("engine: sound %s: %s", j.path, why);
                    std::lock_guard<std::mutex> l(g_mx);
                    g_sink.failed.push_back(j.id);
                }
            }
            if (j.kind == LoadJob::Reload && j.req) {
                j.req->ok = reload_here(j.req->reason, j.req->borrow, j.req->all, &j.req->summary);
                xSemaphoreGive(j.req->done);
            }
            // A Reload job without a request only wakes the loader: it waits below until g_reload_at, for the rest
            // of a batch of files.
        }
        const int64_t due = g_reload_at.load();
        if (due >= 0 && now_ms() >= due && nerf_link::files_busy()) {
            // Files are still coming (a Send): reading the sounds now would slow the transfer, and the next file would
            // only mean another reload. Once they stop.
            g_reload_at = now_ms() + kReloadDelayMs;
        } else if (due >= 0 && now_ms() >= due) {
            g_reload_at = -1;
            reload_here(g_reload_reason.load(), true, g_reload_all.exchange(false));
        }
    }
}

// ---- Status and commands ----

void write_issues(hwtest::JsonWriter& w, const std::vector<engine::Issue>& is, size_t max) {
    std::string js;
    std::vector<engine::Issue> first(is.begin(), is.begin() + static_cast<long>(std::min(max, is.size())));
    engine::write_json(engine::issues_to_json(first), js);
    w.key("issues").raw(js.c_str());
}

void status(hwtest::JsonWriter& w) {
    std::lock_guard<std::mutex> l(g_mx);
    w.begin_object();
    if (!g_cur) {
        w.kv("state", "not loaded").end_object();
        return;
    }
    const Loaded& L = *g_cur;
    w.kv("state", L.ok ? (g_eng.on() ? "running" : "off") : L.state.c_str())
        .kv("profile", L.name.c_str())
        .kv("reason", L.reason.c_str())
        .kv("reloads", static_cast<unsigned>(g_reloads.load()))
        .kv("errors", engine::count_errors(L.issues))
        .kv("warnings", static_cast<int>(L.issues.size()) - engine::count_errors(L.issues))
        .kv("load_ms", static_cast<unsigned>(L.load_ms))
        .kv("loader_stack_free", g_loader ? static_cast<unsigned>(uxTaskGetStackHighWaterMark(g_loader)) : 0u)
        .kv("engine_stack_free", g_task ? static_cast<unsigned>(uxTaskGetStackHighWaterMark(g_task)) : 0u);
    write_issues(w, L.issues, 5);
    w.key("sounds").begin_object()
        .kv("named", static_cast<unsigned>(L.sounds.size()))
        .kv("in_memory", L.preloaded)
        .kv("kb", static_cast<unsigned>(L.preload_bytes / 1024))
        .kv("missing", L.missing)
        .kv("playing", static_cast<unsigned>(g_sink.active.size()))
        .end_object();
    const int sp = g_eng.state_page();
    w.kv("page", sp >= 0 ? g_eng.profile().pages[static_cast<size_t>(sp)].name.c_str() : "");
    w.key("running").begin_array();
    for (int i : g_eng.running()) w.str(g_eng.profile().pages[static_cast<size_t>(i)].name.c_str());
    w.end_array();
    w.kv("threads", g_eng.threads());
    w.key("vars").begin_object();
    for (size_t i = 0; i < g_eng.profile().vars.size(); ++i)
        w.kv(g_eng.profile().vars[i].name.c_str(), g_eng.var(static_cast<int>(i)));
    w.end_object();
    w.end_object();
}

int find_page(const std::string& name) {
    const auto& pages = g_eng.profile().pages;
    for (size_t i = 0; i < pages.size(); ++i)
        if (strcasecmp(pages[i].name.c_str(), name.c_str()) == 0) return static_cast<int>(i);
    return -1;
}
int find_var(const std::string& name) {
    const auto& vars = g_eng.profile().vars;
    for (size_t i = 0; i < vars.size(); ++i)
        if (strcasecmp(vars[i].name.c_str(), name.c_str()) == 0) return static_cast<int>(i);
    return -1;
}

// The rest of the command line from argument i, joined with spaces ("eng.run Empty click").
std::string rest(hwtest::Context& c, int from) {
    std::string s;
    for (int i = from; i <= c.nargs(); ++i) {
        if (!s.empty()) s += ' ';
        s += c.arg(i, "");
    }
    return s;
}

// The actions both the console and the link use. g_mx held. false with why.
bool do_run(const std::string& page, std::string& why) {
    const int i = find_page(page);
    if (i < 0) return why = "no such page: " + page, false;
    if (!g_eng.on()) return why = "the engine is off", false;
    g_eng.start_page(i, now_ms());
    return true;
}
bool do_stop(const std::string& page, std::string& why) {
    if (strcasecmp(page.c_str(), "all") == 0) {
        g_eng.stop_all(now_ms());
        return true;
    }
    const int i = find_page(page);
    if (i < 0) return why = "no such page: " + page, false;
    if (!g_eng.halt_page(i, now_ms())) return why = page + " is not running", false;
    return true;
}
bool do_set(const std::string& var, double value, std::string& why) {
    const int i = find_var(var);
    if (i < 0) return why = "no such variable: " + var, false;
    g_eng.set_var(i, static_cast<int32_t>(std::lround(std::max(-2e9, std::min(2e9, value)))), now_ms());
    return true;
}

void print_state(hwtest::Context& c) {
    const int sp = g_eng.state_page();
    c.printf("profile %s, engine %s, page %s, threads %d\n", g_cur ? g_cur->name.c_str() : "(none)",
             g_eng.on() ? "on" : "off", sp >= 0 ? g_eng.profile().pages[static_cast<size_t>(sp)].name.c_str() : "-",
             g_eng.threads());
    for (const auto& v : g_eng.snapshot(now_ms())) {
        c.printf("  %s%s at %s: %s", v.parent >= 0 ? "  branch of " : "", g_eng.profile().pages[static_cast<size_t>(v.page)].name.c_str(),
                 v.path.c_str(), v.wait);
        if (v.left_ms >= 0) c.printf(" %lld ms", static_cast<long long>(v.left_ms));
        if (v.sound) c.printf(" sound %u", static_cast<unsigned>(v.sound));
        if (!v.event.empty()) c.printf(" %s", v.event.c_str());
        c.printf("\n");
    }
    for (size_t i = 0; i < g_eng.profile().vars.size(); ++i)
        c.printf("  %s = %d\n", g_eng.profile().vars[i].name.c_str(), g_eng.var(static_cast<int>(i)));
}

hwtest::Result cmd_status(hwtest::Context& c) {
    std::lock_guard<std::mutex> l(g_mx);
    if (g_cur) {
        const Loaded& L = *g_cur;
        c.printf("%s (%s): %u sounds, %d in memory (%u KB), %d missing, %d error(s), %d warning(s), %u reload(s)\n",
                 L.ok ? "loaded" : L.state.c_str(), L.reason.c_str(), static_cast<unsigned>(L.sounds.size()), L.preloaded,
                 static_cast<unsigned>(L.preload_bytes / 1024), L.missing, engine::count_errors(L.issues),
                 static_cast<int>(L.issues.size()) - engine::count_errors(L.issues), static_cast<unsigned>(g_reloads.load()));
        for (const auto& kv : L.sounds)
            c.printf("  sound %-16s %s\n", kv.first.c_str(),
                     kv.second.path.empty() ? "missing" : kv.second.clip ? "in memory" : "from the drive when played");
        for (const auto& i : L.issues)
            c.printf("  %s %s: %s\n", i.level == engine::Level::Error ? "error" : "warning", i.where.c_str(), i.msg.c_str());
    }
    print_state(c);
    return g_cur && g_cur->ok ? hwtest::Result::Info : hwtest::Result::Fail;
}

hwtest::Result cmd_run(hwtest::Context& c) {
    std::lock_guard<std::mutex> l(g_mx);
    std::string why;
    if (!do_run(rest(c, 1), why)) {
        c.printf("%s\n", why.c_str());
        return hwtest::Result::Fail;
    }
    print_state(c);
    return hwtest::Result::Pass;
}

hwtest::Result cmd_stop(hwtest::Context& c) {
    std::lock_guard<std::mutex> l(g_mx);
    std::string why;
    if (!do_stop(c.nargs() ? rest(c, 1) : "all", why)) {
        c.printf("%s\n", why.c_str());
        return hwtest::Result::Fail;
    }
    print_state(c);
    return hwtest::Result::Pass;
}

hwtest::Result cmd_event(hwtest::Context& c) {
    std::lock_guard<std::mutex> l(g_mx);
    std::string why;
    if (!g_eng.inject(rest(c, 1), now_ms(), &why)) {
        c.printf("%s\n", why.c_str());
        return hwtest::Result::Fail;
    }
    print_state(c);
    return hwtest::Result::Pass;
}

hwtest::Result cmd_set(hwtest::Context& c) {
    if (c.nargs() < 2) {
        c.printf("eng.set <variable> <value>\n");
        return hwtest::Result::Fail;
    }
    std::lock_guard<std::mutex> l(g_mx);
    std::string why;
    if (!do_set(c.arg(1), c.arg_float(2, 0), why)) {
        c.printf("%s\n", why.c_str());
        return hwtest::Result::Fail;
    }
    print_state(c);
    return hwtest::Result::Pass;
}

hwtest::Result cmd_reload(hwtest::Context& c) {
    std::string s;
    const bool ok = reload("command", true, c.nargs() && strcmp(c.arg(1), "all") == 0, &s);
    c.printf("%s\n", s.c_str());
    return ok ? hwtest::Result::Pass : hwtest::Result::Fail;
}

// ---- Link: engine.* and trace.stream ----

void reply_state(nerf_link::Reply& r) {
    const int sp = g_eng.state_page();
    r.key("on").boolean(g_eng.on());
    r.key("profile").str(g_cur ? g_cur->name : std::string());
    r.key("state").str(sp >= 0 ? g_eng.profile().pages[static_cast<size_t>(sp)].name : std::string());
    r.key("snap").value(engine::Trace::snapshot(g_eng, now_ms(), g_rgb.data(), static_cast<int>(g_rgb.size() / 3)));
}

template <typename F>
nerf_link::Server::Handler with_engine(F fn) {
    return [fn](const engine::Value& req, nerf_link::Reply& r) {
        std::lock_guard<std::mutex> l(g_mx);
        std::string why;
        if (!fn(req, why)) {
            r.fail(why);
            return;
        }
        reply_state(r);
    };
}

bool pump(bool connected, int64_t now) {
    static int64_t next = 0;
    std::lock_guard<std::mutex> l(g_mx);
    if (!connected) {
        g_trace_on = false;
        g_trace.clear();
        return false;
    }
    if (!g_trace_on) return false;
    if (now < next) return true;
    next = now + (nerf_link::files_busy() ? kTraceBusyMs : kTraceEveryMs);
    engine::Value snap = engine::Trace::snapshot(g_eng, now, g_rgb.data(), static_cast<int>(g_rgb.size() / 3));
    const bool changed = g_trace.changed(snap);
    if (!changed && !g_trace.pending()) return true;
    const uint32_t drop = g_trace.dropped();
    engine::Value recs = g_trace.take(kTraceRecsPerEvent);
    nerf_link::send_event("trace", [&](nerf_link::Reply& r) {
        r.key("t").integer(now);
        r.key("rec").value(recs);
        if (drop) r.key("drop").integer(drop);
        if (changed) r.key("snap").value(snap);
    });
    return true;
}

void add_link_commands() {
    nerf_link::add_command("engine.run", with_engine([](const engine::Value& q, std::string& why) {
        return do_run(q["page"].as_string(), why);
    }));
    nerf_link::add_command("engine.stop", with_engine([](const engine::Value& q, std::string& why) {
        const std::string p = q["page"].as_string();
        return do_stop(p.empty() ? "all" : p, why);
    }));
    nerf_link::add_command("engine.event", with_engine([](const engine::Value& q, std::string& why) {
        return g_eng.inject(q["name"].as_string(), now_ms(), &why);
    }));
    nerf_link::add_command("engine.fire", with_engine([](const engine::Value& q, std::string& why) {
        if (!q["start"].is_number()) return why = "start should be a number (its place in main.starts)", false;
        return g_eng.fire_start(static_cast<int>(q["start"].as_number()), now_ms(), &why);
    }));
    // A button pressed or let go on the web page: as a real one, through the board's own button timing.
    nerf_link::add_command("engine.button", [](const engine::Value& q, nerf_link::Reply& r) {
        const std::string b = q["button"].as_string();
        if (b != "trigger" && b != "side") {
            r.fail("button should be \"trigger\" or \"side\"");
            return;
        }
        Edge x{static_cast<uint8_t>(b == "trigger" ? 0 : 1), q["down"].as_bool(false), static_cast<uint32_t>(now_ms())};
        if (!g_edges || xQueueSend(g_edges, &x, 0) != pdTRUE) {
            r.fail("the engine is busy");
            return;
        }
        if (g_task) xTaskNotifyGive(g_task);
        r.key("down").boolean(x.down);
    });
    nerf_link::add_command("engine.set", with_engine([](const engine::Value& q, std::string& why) {
        if (!q["value"].is_number()) return why = "value should be a number", false;
        return do_set(q["var"].as_string(), q["value"].as_number(), why);
    }));
    nerf_link::add_command("engine.state", with_engine([](const engine::Value&, std::string&) { return true; }));
    nerf_link::add_command("engine.reload", [](const engine::Value&, nerf_link::Reply& r) {
        std::string s;
        if (!reload("link", true, false, &s)) {
            r.fail(s);
            return;
        }
        std::lock_guard<std::mutex> l(g_mx);
        r.key("summary").str(s);
        if (g_cur) {
            engine::Value is = engine::issues_to_json(g_cur->issues);
            r.key("issues").value(is);
        }
        reply_state(r);
    });
    nerf_link::add_command("trace.stream", [](const engine::Value& q, nerf_link::Reply& r) {
        std::lock_guard<std::mutex> l(g_mx);
        g_trace_on = q["on"].as_bool(false);
        g_trace.clear();
        r.key("on").boolean(g_trace_on);
        if (g_trace_on) {
            engine::Value snap = engine::Trace::snapshot(g_eng, now_ms(), g_rgb.data(), static_cast<int>(g_rgb.size() / 3));
            g_trace.changed(snap);
            r.key("t").integer(now_ms());
            r.key("profile").str(g_cur ? g_cur->name : std::string());
            r.key("snap").value(snap);
        }
    });
    // "Turn off" on the web pages. Replies first, then turns off in order: with a profile running, its shutdown start
    // blocks run (1.5 s, as for its own turn-off block); with none, 300 ms after the reply. On USB the board cannot cut
    // its power and stays in standby (power::shutdown) until USB goes or the trigger is pressed.
    nerf_link::add_command("power.off", [](const engine::Value&, nerf_link::Reply& r) {
        std::lock_guard<std::mutex> l(g_mx);
        const int64_t now = now_ms();
        const bool profile = g_running && g_eng.on() && !g_off;
        if (!g_remote_off.exchange(true)) {
            if (profile) g_eng.request_off(now);  // the sink's power_off follows after the shutdown blocks
            // The latest time, also if the engine never gets there (a stuck shutdown block, no profile).
            g_remote_off_at = now + (profile ? kRemoteOffProfileMs : kRemoteOffMs);
        }
        r.key("profile").boolean(profile);
        r.key("usb").boolean(power::usb_present());
        r.key("after_ms").integer(profile ? 1500 : kRemoteOffMs);
        if (g_task) xTaskNotifyGive(g_task);
    });
    nerf_link::set_pump(pump);
}

void on_drive_back(const char*) {
    g_reload_all = false;  // the files are compared by size and time
    g_reload_reason = "usb";
    g_reload_at = now_ms();
    LoadJob j = {};  // wake the loader
    j.kind = LoadJob::Reload;
    if (g_jobs) xQueueSend(g_jobs, &j, 0);
}

}  // namespace

esp_err_t init() {
    hwtest::add({"eng.status", "", "The behaviour engine: the profile, its sounds and problems, the pages running", cmd_status,
                 hwtest::kAuto});
    hwtest::add({"eng.run", "<page>", "Start a page of the profile, whatever its priority", cmd_run, hwtest::kNone});
    hwtest::add({"eng.stop", "[page|all]", "Stop a page (its stopped blocks run), or every page and sound", cmd_stop,
                 hwtest::kNone});
    hwtest::add({"eng.event", "<event>", "An event as if it happened: trigger.press, side.held 1200, motion.rack, idle",
                 cmd_event, hwtest::kNone});
    hwtest::add({"eng.set", "<variable> <value>", "Set a variable of the profile", cmd_set, hwtest::kNone});
    hwtest::add({"eng.reload", "[all]", "Read config.json, the profile and its sounds again (all: every sound)", cmd_reload,
                 hwtest::kNone});
    hwtest::add_status("engine", status);
    add_link_commands();
    storage::add_reload_hook(on_drive_back);

    g_edges = xQueueCreate(16, sizeof(Edge));
    g_jobs = xQueueCreate(8, sizeof(LoadJob));
    if (!g_edges || !g_jobs) return ESP_ERR_NO_MEM;
    g_sink.fsm = g_fsm;
    g_eng.set_seed(static_cast<uint32_t>(esp_timer_get_time()) ^ 0x9E3779B9u);
    if (xTaskCreatePinnedToCore(loader_task, "eng_load", kLoaderStack, nullptr, 3, &g_loader, tskNO_AFFINITY) != pdPASS)
        return ESP_ERR_NO_MEM;
    reload("boot", false, true);
    return ESP_OK;
}

void start() {
    inputs::add_listener(on_input);  // before reading the trigger, so no edge is missed
    {
        std::lock_guard<std::mutex> l(g_mx);
        const int64_t now = now_ms();
        for (auto& f : g_fsm) f.reset();
        if (inputs::pressed(inputs::Button::Trigger)) g_fsm[0].begin_held(now);  // the pull that turned it on
        if (inputs::pressed(inputs::Button::Mode)) g_fsm[1].begin_held(now);
        g_eng.set_usb(power::usb_present(), now);
        const int mv = power::battery_mv();
        if (mv > 2500 && power::battery_level() != power::Battery::Unknown) g_eng.set_battery(static_cast<float>(mv) / 1000.0f, now);
        g_eng.power_on(now);
        g_running = true;
    }
    xTaskCreatePinnedToCore(engine_task, "engine", 8192, nullptr, 5, &g_task, 1);
}

void off() {
    g_off = true;
    std::lock_guard<std::mutex> l(g_mx);
    g_sink.stop(0, "all");
}

void on_file_changed(const char* path) {
    if (!path) return;
    std::string p = path;
    while (!p.empty() && p[0] == '/') p.erase(0, 1);
    const std::string lp = lower(p);
    bool use = lp == "config.json";
    {
        std::lock_guard<std::mutex> l(g_mx);
        if (g_cur && !g_cur->name.empty()) {
            const std::string dir = lower("profiles/" + g_cur->name + "/");
            if (lp.compare(0, dir.size(), dir) == 0) use = true;
            if (lp.compare(0, 7, "sounds/") == 0 && g_cur->sounds.count(lp.substr(7))) use = true;
        }
    }
    if (!use) return;
    g_reload_reason = "link";
    g_reload_at = now_ms() + kReloadDelayMs;
    LoadJob j = {};  // wake the loader, which then waits for the time above
    j.kind = LoadJob::Reload;
    if (g_jobs) xQueueSend(g_jobs, &j, 0);
}

}  // namespace player

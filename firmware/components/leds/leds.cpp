// LED output on the ESP32-S3: LED_EN power order, SPI (clocked types) and RMT (one-wire types), the render task.
//
// Two locks. g_mu guards the settings, the frame and the counters; it is held only for short copies. g_hw guards the
// hardware (LED_EN, the SPI bus, the RMT channels, the pins) and is held by whoever powers, sends or reconfigures.
// Lock order: g_hw, then g_mu. Frames are sent only by the render task and by off() / reconfiguration (black).
#include "leds/leds.h"

#include <atomic>
#include <cstring>
#include <initializer_list>

#include "board/board.h"
#include "driver/gpio.h"
#include "driver/rmt_tx.h"
#include "driver/spi_master.h"
#include "effects.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "leds_internal.h"
#include "nerf_core/flash_pause.h"
#include "sdkconfig.h"
#include "soc/soc_caps.h"

namespace leds {
namespace {

const char* TAG = "leds";

constexpr uint16_t kMaxTotal = 2 * kMaxPerChain;
constexpr uint32_t kFrameMs = 10;            // render task period (100 Hz)
constexpr int64_t kRefreshUs = 1000 * 1000;  // resend an unchanged frame this often, in case one was garbled
constexpr int64_t kManualHoldUs = static_cast<int64_t>(leds::kManualHoldMs) * 1000;
constexpr uint32_t kRmtResolutionHz = 40 * 1000 * 1000;  // 25 ns ticks
constexpr spi_host_device_t kSpiHost = SPI2_HOST;
constexpr uint32_t kMinClockHz = 100 * 1000;
constexpr uint32_t kMaxClockHz = 20 * 1000 * 1000;

struct Mutex {
    StaticSemaphore_t buf;
    SemaphoreHandle_t h;
    Mutex() { h = xSemaphoreCreateMutexStatic(&buf); }
};
Mutex g_mu;  // settings, frame, counters
Mutex g_hw;  // hardware

struct Guard {
    SemaphoreHandle_t h;
    explicit Guard(Mutex& m) : h(m.h) { xSemaphoreTake(h, portMAX_DELAY); }
    ~Guard() { xSemaphoreGive(h); }
    Guard(const Guard&) = delete;
    Guard& operator=(const Guard&) = delete;
};

struct Chain {
    Type type = Type::APA102;
    uint16_t count = 0;
    Order order;
};

struct Config {
    Chain ch[2];
    uint32_t clock_hz = CONFIG_NERF_LEDS_SPI_HZ;
    OneWireTiming custom = type_info(Type::Custom).timing;
    uint8_t hw_brightness = 31;
    uint16_t ma_per_channel = CONFIG_NERF_LEDS_MA_PER_CHANNEL;
    uint16_t idle_ua_per_led = CONFIG_NERF_LEDS_IDLE_UA_PER_LED;
};

bool clocked(const Config& c) { return type_info(c.ch[0].type).clocked; }
uint16_t chain2_count(const Config& c) { return clocked(c) ? 0 : c.ch[1].count; }
uint16_t total(const Config& c) { return static_cast<uint16_t>(c.ch[0].count + chain2_count(c)); }

// ---- Guarded by g_mu ----
Config g_cfg;
Rgbw g_frame[kMaxTotal];
bool g_dirty = true;
fx::Params g_fx;
int64_t g_fx_t0_us = 0;
uint8_t g_brightness = 255;
uint32_t g_config_max_ma = NERF_LED_MAX_MA_BATTERY;
bool g_usb_present = true;  // stricter ceiling until the power module says otherwise
bool g_hold = false;
int64_t g_manual_until_us = 0;  // engine frames are ignored until then (a test command drew something)
uint32_t g_engine_frames = 0, g_engine_ignored = 0;
// Written by the hardware side, read by status().
bool g_powered = false;
uint32_t g_clock_real_hz = 0;
uint32_t g_est_ua = 0, g_want_ua = 0;
uint32_t g_limit_q16 = kQ16One;
uint32_t g_frames = 0, g_errors = 0;

std::atomic<bool> g_paused{false};
bool g_inited = false;

// ---- Guarded by g_hw ----
struct RmtArg {
    rmt_symbol_word_t bit0, bit1, reset;
};
struct Hw {
    bool powered = false;
    Config cfg;  // the configuration the drivers were started with
    bool spi_bus = false;
    spi_device_handle_t spi = nullptr;
    rmt_channel_handle_t rmt[2] = {nullptr, nullptr};
    rmt_encoder_handle_t enc[2] = {nullptr, nullptr};
    RmtArg arg[2];
    Limiter limiter{50};  // back to full over 0.5 s
    int64_t black_since_us = 0;
    int64_t last_send_us = 0;
    int64_t retry_after_us = 0;  // after a failed start, wait before trying again
    bool have_last = false;
    Rgbw snap[kMaxTotal];
    Rgbw out[kMaxTotal];
    Rgbw last[kMaxTotal];
};
Hw g_h;
DMA_ATTR WORD_ALIGNED_ATTR uint8_t g_spi_buf[(4 + 4 * kMaxPerChain + 4 + (kMaxPerChain + 15) / 16 + 3) & ~3u];
WORD_ALIGNED_ATTR uint8_t g_rmt_buf[2][4 * kMaxPerChain];
Rgbw g_black[kMaxTotal];  // stays all zero

uint32_t ceiling_locked() {
    return effective_ceiling_ma(g_config_max_ma, g_usb_present, NERF_LED_MAX_MA_BATTERY, NERF_LED_MAX_MA_USB);
}

void count_error() {
    Guard g(g_mu);
    ++g_errors;
}

// ---- Pins ----

// Clock and data as plain GPIO outputs driven low, with the pull-down on for the moments a driver lets go of them.
void pins_low() {
    for (gpio_num_t p : {pins::LED_CLK, pins::LED_DATA}) {
        gpio_set_level(p, 0);
        gpio_output_enable(p);  // takes the pin back from SPI or RMT at once
        gpio_pulldown_en(p);
    }
}

esp_err_t pins_init() {
    // LED_EN low first, then clock and data low.
    gpio_set_level(pins::LED_EN, 0);
    gpio_config_t en = {};
    en.pin_bit_mask = 1ULL << pins::LED_EN;
    en.mode = GPIO_MODE_OUTPUT;
    ESP_RETURN_ON_ERROR(gpio_config(&en), TAG, "LED_EN");
    gpio_set_level(pins::LED_CLK, 0);
    gpio_set_level(pins::LED_DATA, 0);
    gpio_config_t io = {};
    io.pin_bit_mask = (1ULL << pins::LED_CLK) | (1ULL << pins::LED_DATA);
    io.mode = GPIO_MODE_OUTPUT;
    io.pull_down_en = GPIO_PULLDOWN_ENABLE;
    ESP_RETURN_ON_ERROR(gpio_config(&io), TAG, "LED_CLK/LED_DATA");
    return ESP_OK;
}

// ---- Drivers ----

uint16_t to_ticks_ns(uint32_t ns) {
    uint64_t t = (static_cast<uint64_t>(ns) * kRmtResolutionHz + 500000000ull) / 1000000000ull;
    if (t < 1) t = 1;
    if (t > 32767) t = 32767;
    return static_cast<uint16_t>(t);
}

void make_symbols(const OneWireTiming& t, RmtArg* a) {
    a->bit0 = {};
    a->bit0.level0 = 1;
    a->bit0.duration0 = to_ticks_ns(t.t0h_ns);
    a->bit0.level1 = 0;
    a->bit0.duration1 = to_ticks_ns(t.t0l_ns);
    a->bit1 = {};
    a->bit1.level0 = 1;
    a->bit1.duration0 = to_ticks_ns(t.t1h_ns);
    a->bit1.level1 = 0;
    a->bit1.duration1 = to_ticks_ns(t.t1l_ns);
    uint16_t half = to_ticks_ns(static_cast<uint32_t>(t.reset_us) * 1000 / 2);
    a->reset = {};
    a->reset.level0 = 0;
    a->reset.duration0 = half;
    a->reset.level1 = 0;
    a->reset.duration1 = half;
}

// Encodes as many whole bytes as fit, MSB first, then the reset gap. Runs in the RMT interrupt while refilling, so it
// is in IRAM and reads only internal RAM (g_h.arg, g_rmt_buf); with CONFIG_RMT_TX_ISR_CACHE_SAFE it keeps running
// during flash writes.
IRAM_ATTR size_t rmt_encode_cb(const void* data, size_t size, size_t written, size_t free_syms, rmt_symbol_word_t* sym,
                     bool* done, void* arg) {
    const auto* a = static_cast<const RmtArg*>(arg);
    const auto* bytes = static_cast<const uint8_t*>(data);
    size_t pos = written / 8;
    if (pos >= size) {
        if (free_syms < 1) return 0;
        sym[0] = a->reset;
        *done = true;
        return 1;
    }
    size_t n = free_syms / 8;
    if (n > size - pos) n = size - pos;
    size_t k = 0;
    for (size_t i = 0; i < n; ++i) {
        uint8_t b = bytes[pos + i];
        for (uint8_t mask = 0x80; mask; mask >>= 1) sym[k++] = (b & mask) ? a->bit1 : a->bit0;
    }
    return k;
}

const OneWireTiming& timing_for(const Config& c, Type t) {
    return t == Type::Custom ? c.custom : type_info(t).timing;
}

void drivers_stop() {
    if (g_h.spi) {
        spi_bus_remove_device(g_h.spi);
        g_h.spi = nullptr;
    }
    if (g_h.spi_bus) {
        spi_bus_free(kSpiHost);
        g_h.spi_bus = false;
    }
    for (int k = 0; k < 2; ++k) {
        if (g_h.rmt[k]) {
            rmt_disable(g_h.rmt[k]);
            rmt_del_channel(g_h.rmt[k]);
            g_h.rmt[k] = nullptr;
        }
        if (g_h.enc[k]) {
            rmt_del_encoder(g_h.enc[k]);
            g_h.enc[k] = nullptr;
        }
    }
}

esp_err_t drivers_start(const Config& c) {
    if (clocked(c)) {
        spi_bus_config_t bus = {};
        for (int& io : bus.iocfg) io = -1;
        bus.mosi_io_num = pins::LED_DATA;
        bus.sclk_io_num = pins::LED_CLK;
        bus.data_io_default_level = false;  // data low between frames
        bus.max_transfer_sz = sizeof g_spi_buf;
        bus.flags = SPICOMMON_BUSFLAG_MASTER;
        ESP_RETURN_ON_ERROR(spi_bus_initialize(kSpiHost, &bus, SPI_DMA_CH_AUTO), TAG, "spi bus");
        g_h.spi_bus = true;
        spi_device_interface_config_t dev = {};
        dev.mode = 0;  // clock idles low, data read on the rising edge
        dev.clock_speed_hz = static_cast<int>(c.clock_hz);
        dev.spics_io_num = -1;
        dev.queue_size = 1;
        ESP_RETURN_ON_ERROR(spi_bus_add_device(kSpiHost, &dev, &g_h.spi), TAG, "spi device");
        int khz = 0;
        if (spi_device_get_actual_freq(g_h.spi, &khz) == ESP_OK) {
            Guard g(g_mu);
            g_clock_real_hz = static_cast<uint32_t>(khz) * 1000;
        }
        return ESP_OK;
    }
    const gpio_num_t gpio[2] = {pins::LED_DATA, pins::LED_CLK};
    for (int k = 0; k < 2; ++k) {
        uint16_t n = k == 0 ? c.ch[0].count : chain2_count(c);
        if (n == 0) continue;
        make_symbols(timing_for(c, c.ch[k].type), &g_h.arg[k]);
        rmt_tx_channel_config_t tx = {};
        tx.gpio_num = gpio[k];
        tx.clk_src = RMT_CLK_SRC_DEFAULT;
        tx.resolution_hz = kRmtResolutionHz;
        tx.mem_block_symbols = k == 0 ? 2 * SOC_RMT_MEM_WORDS_PER_CHANNEL : SOC_RMT_MEM_WORDS_PER_CHANNEL;
        tx.trans_queue_depth = 2;
        tx.flags.init_level = 0;
        esp_err_t err = rmt_new_tx_channel(&tx, &g_h.rmt[k]);
        if (err != ESP_OK && k == 0) {  // two blocks taken by someone else: try with one
            tx.mem_block_symbols = SOC_RMT_MEM_WORDS_PER_CHANNEL;
            err = rmt_new_tx_channel(&tx, &g_h.rmt[k]);
        }
        ESP_RETURN_ON_ERROR(err, TAG, "rmt channel %d", k + 1);
        rmt_simple_encoder_config_t ec = {};
        ec.callback = rmt_encode_cb;
        ec.arg = &g_h.arg[k];
        ec.min_chunk_size = 8;
        ESP_RETURN_ON_ERROR(rmt_new_simple_encoder(&ec, &g_h.enc[k]), TAG, "rmt encoder");
        ESP_RETURN_ON_ERROR(rmt_enable(g_h.rmt[k]), TAG, "rmt enable");
    }
    return ESP_OK;
}

// Sends px (both chains) with the running drivers. Blocks until the frame is out.
esp_err_t send(const Rgbw* px, uint8_t hw_brightness) {
    const Config& c = g_h.cfg;
    if (clocked(c)) {
        if (!g_h.spi) return ESP_ERR_INVALID_STATE;
        size_t n = encode_clocked(c.ch[0].type, px, c.ch[0].count, c.ch[0].order, hw_brightness, g_spi_buf,
                                  sizeof g_spi_buf);
        if (n == 0) return ESP_ERR_INVALID_SIZE;
        spi_transaction_t t = {};
        t.length = n * 8;
        t.tx_buffer = g_spi_buf;
        return spi_device_transmit(g_h.spi, &t);
    }
    rmt_transmit_config_t tc = {};
    tc.loop_count = 0;
    tc.flags.eot_level = 0;
    esp_err_t err = ESP_OK;
    const Rgbw* p = px;
    for (int k = 0; k < 2; ++k) {
        uint16_t n = k == 0 ? c.ch[0].count : chain2_count(c);
        if (g_h.rmt[k] && n) {
            size_t len = encode_onewire(p, n, c.ch[k].order, g_rmt_buf[k], sizeof g_rmt_buf[k]);
            esp_err_t e = len ? rmt_transmit(g_h.rmt[k], g_h.enc[k], g_rmt_buf[k], len, &tc) : ESP_ERR_INVALID_SIZE;
            if (e != ESP_OK) err = e;
        }
        p += n;
    }
    for (int k = 0; k < 2; ++k) {
        if (g_h.rmt[k]) {
            esp_err_t e = rmt_tx_wait_all_done(g_h.rmt[k], 100);
            if (e != ESP_OK) err = e;
        }
    }
    return err;
}

void set_powered_flag(bool on) {
    Guard g(g_mu);
    g_powered = on;
    if (!on) g_est_ua = 0;
}

// Off in order: black, clock and data low and held, then LED_EN low. Call with g_hw held.
void power_down() {
    if (g_h.powered) {
        if (send(g_black, 0) != ESP_OK) count_error();
    }
    pins_low();     // take the pins back from the drivers, driven low
    drivers_stop(); // the drivers float the pins as they let go: the pull-downs hold them
    pins_low();     // driven low again
    gpio_set_level(pins::LED_EN, 0);
    if (g_h.powered) ESP_LOGI(TAG, "off");
    g_h.powered = false;
    g_h.have_last = false;
    g_h.black_since_us = 0;
    set_powered_flag(false);
}

// On in order: clock and data are already low; LED_EN high, wait for the 5 V, then start the drivers. Call with g_hw
// held. The caller sends a frame next (APA102s can show random colours at power-up until they get one).
esp_err_t power_up(const Config& c) {
    if (g_h.powered) return ESP_OK;
    pins_low();
    gpio_set_level(pins::LED_EN, 1);
    vTaskDelay(pdMS_TO_TICKS(CONFIG_NERF_LEDS_EN_SETTLE_MS));
    g_h.cfg = c;
    esp_err_t err = drivers_start(c);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "driver start failed: %s", esp_err_to_name(err));
        count_error();
        g_h.powered = false;
        drivers_stop();
        pins_low();
        gpio_set_level(pins::LED_EN, 0);
        return err;
    }
    g_h.powered = true;
    g_h.have_last = false;
    set_powered_flag(true);
    ESP_LOGI(TAG, "on: %s x%u", type_info(c.ch[0].type).name, static_cast<unsigned>(total(c)));
    return ESP_OK;
}

bool same_drivers(const Config& a, const Config& b) {
    if (a.ch[0].type != b.ch[0].type || a.ch[0].count != b.ch[0].count) return false;
    if (memcmp(&a.ch[0].order, &b.ch[0].order, sizeof(Order)) != 0) return false;
    if (chain2_count(a) != chain2_count(b)) return false;
    if (chain2_count(a) && (a.ch[1].type != b.ch[1].type || memcmp(&a.ch[1].order, &b.ch[1].order, sizeof(Order))))
        return false;
    if (clocked(a) && a.clock_hz != b.clock_hz) return false;
    if (memcmp(&a.custom, &b.custom, sizeof(OneWireTiming)) != 0) return false;
    return true;
}

// ---- Render ----

void render_once() {
    Guard hw(g_hw);
    int64_t now = esp_timer_get_time();

    Config cfg;
    uint8_t bright;
    uint32_t ceiling;
    bool dirty, hold;
    fx::Params fxp;
    int64_t fx_t0;
    {
        Guard g(g_mu);
        cfg = g_cfg;
        bright = g_brightness;
        ceiling = ceiling_locked();
        dirty = g_dirty;
        g_dirty = false;
        hold = g_hold;
        fxp = g_fx;
        fx_t0 = g_fx_t0_us;
        if (fxp.kind == Effect::None) memcpy(g_h.snap, g_frame, sizeof(Rgbw) * total(cfg));
    }
    uint16_t n = total(cfg);
    uint16_t n0 = cfg.ch[0].count;
    if (fxp.kind != Effect::None) fx::render(fxp, static_cast<uint32_t>((now - fx_t0) / 1000), g_h.snap, n);

    // A setting changed under running drivers (set_chain normally restarts them itself).
    if (g_h.powered && !same_drivers(cfg, g_h.cfg)) power_down();

    // Global brightness, then the current limit over both chains (they share the 5 V).
    CurrentModel m;
    m.ma_per_channel = cfg.ma_per_channel;
    m.idle_ua_per_led = cfg.idle_ua_per_led;
    m.hw_brightness = clocked(cfg) ? cfg.hw_brightness : 31;
    uint8_t nch0 = clocked(cfg) ? 3 : cfg.ch[0].order.n;
    uint8_t nch1 = cfg.ch[1].order.n;
    scale_frame(g_h.snap, g_h.snap, n, brightness_q16(bright));
    uint32_t sum = channel_sum(g_h.snap, n0, nch0) + channel_sum(g_h.snap + n0, static_cast<uint16_t>(n - n0), nch1);
    uint32_t q = g_h.limiter.update(sum, n, m, ceiling);
    scale_frame(g_h.snap, g_h.out, n, q);
    uint32_t out_sum = channel_sum(g_h.out, n0, nch0) + channel_sum(g_h.out + n0, static_cast<uint16_t>(n - n0), nch1);
    bool black = out_sum == 0;
    {
        Guard g(g_mu);
        g_want_ua = estimate_ua(sum, n, m);
        g_limit_q16 = q;
    }

    if (g_paused.load()) return;  // flash write: hold the last frame, change nothing

    if (!g_h.powered) {
        if ((black && !hold) || n == 0 || now < g_h.retry_after_us) return;
        if (power_up(cfg) != ESP_OK) {
            g_h.retry_after_us = now + kRefreshUs;
            return;
        }
        dirty = true;
    }
    bool changed = !g_h.have_last || memcmp(g_h.out, g_h.last, sizeof(Rgbw) * n) != 0;
    if (dirty || changed || now - g_h.last_send_us >= kRefreshUs) {
        if (send(g_h.out, m.hw_brightness) == ESP_OK) {
            memcpy(g_h.last, g_h.out, sizeof(Rgbw) * n);
            g_h.have_last = true;
            g_h.last_send_us = now;
            Guard g(g_mu);
            ++g_frames;
            g_est_ua = estimate_ua(out_sum, n, m);
        } else {
            count_error();
        }
    }
    if (!black || hold) {
        g_h.black_since_us = 0;
    } else if (g_h.black_since_us == 0) {
        g_h.black_since_us = now;
    } else if (now - g_h.black_since_us >= static_cast<int64_t>(CONFIG_NERF_LEDS_AUTO_OFF_MS) * 1000) {
        power_down();
    }
}

void render_task(void*) {
    TickType_t last = xTaskGetTickCount();
    for (;;) {
        render_once();
        xTaskDelayUntil(&last, pdMS_TO_TICKS(kFrameMs));
    }
}

void on_flash_pause(bool paused) { g_paused.store(paused); }

void start_effect(const fx::Params& p) {
    Guard g(g_mu);
    if (g_fx.kind == Effect::None) memset(g_frame, 0, sizeof g_frame);  // the effect owns the frame while it runs
    g_fx = p;
    g_manual_until_us = esp_timer_get_time() + kManualHoldUs;
    g_fx_t0_us = esp_timer_get_time();
    g_dirty = true;
}

// Restart under the hardware lock with a new configuration: off, change, and the next frame turns it on again.
template <typename F>
esp_err_t reconfigure(F&& change) {
    Guard hw(g_hw);
    Config next;
    {
        Guard g(g_mu);
        next = g_cfg;
    }
    esp_err_t err = change(next);
    if (err != ESP_OK) return err;
    if (g_h.powered && !same_drivers(next, g_h.cfg)) power_down();
    Guard g(g_mu);
    g_cfg = next;
    g_dirty = true;
    return ESP_OK;
}

}  // namespace

// ---- Public API ----

esp_err_t init() {
    if (g_inited) return ESP_OK;
    ESP_RETURN_ON_ERROR(pins_init(), TAG, "pins");
    {
        Guard g(g_mu);
#if CONFIG_NERF_LED_TYPE_WS2812
        g_cfg.ch[0].type = Type::WS2812B;
#else
        g_cfg.ch[0].type = Type::APA102;
#endif
        g_cfg.ch[0].count = CONFIG_NERF_LED_COUNT > kMaxPerChain ? kMaxPerChain : CONFIG_NERF_LED_COUNT;
        const TypeInfo& ti = type_info(g_cfg.ch[0].type);
        parse_order(ti.default_order, ti.channels, &g_cfg.ch[0].order);
        g_cfg.ch[1].type = Type::WS2812B;
        g_cfg.ch[1].count = 0;
        parse_order("GRB", 3, &g_cfg.ch[1].order);
    }
    flash_pause::add_hook(on_flash_pause);
    g_paused.store(flash_pause::paused());
    register_commands();
    BaseType_t ok = xTaskCreatePinnedToCore(render_task, "leds", 4096, nullptr, CONFIG_NERF_LEDS_TASK_PRIORITY,
                                            nullptr, tskNO_AFFINITY);
    if (ok != pdPASS) return ESP_ERR_NO_MEM;
    g_inited = true;
    return ESP_OK;
}

void off() {
    if (!g_inited) {  // not started: just make sure the 5 V is off
        gpio_set_level(pins::LED_EN, 0);
        return;
    }
    Guard hw(g_hw);
    {
        Guard g(g_mu);
        g_fx.kind = Effect::None;
        memset(g_frame, 0, sizeof g_frame);
        g_hold = false;
        g_dirty = true;
    }
    power_down();
}

esp_err_t hold_on() {
    Guard hw(g_hw);
    Config c;
    {
        Guard g(g_mu);
        g_hold = true;
        g_dirty = true;
        g_manual_until_us = esp_timer_get_time() + kManualHoldUs;
        c = g_cfg;
    }
    if (g_h.powered) return ESP_OK;
    esp_err_t err = power_up(c);
    if (err == ESP_OK) {
        if (send(g_black, 0) != ESP_OK) count_error();  // first data at once; the render task sends the real frame next
    }
    return err;
}

esp_err_t set_chain(int chain, Type type, uint16_t n, const char* order) {
    if (chain < 0 || chain > 1 || type >= Type::kCount || n > kMaxPerChain) return ESP_ERR_INVALID_ARG;
    const TypeInfo& ti = type_info(type);
    if (chain == 1 && ti.clocked) return ESP_ERR_INVALID_ARG;
    uint8_t nch = ti.channels;
    const char* ord = (order && *order) ? order : ti.default_order;
    if (type == Type::Custom && order && *order) nch = static_cast<uint8_t>(strlen(order) == 4 ? 4 : 3);
    Order o;
    if (!parse_order(ord, nch, &o)) return ESP_ERR_INVALID_ARG;
    if (ti.clocked && o.n != 3) return ESP_ERR_INVALID_ARG;
    return reconfigure([&](Config& c) {
        if (chain == 1 && n > 0 && clocked(c)) return ESP_ERR_INVALID_STATE;
        c.ch[chain].type = type;
        c.ch[chain].count = n;
        c.ch[chain].order = o;
        if (chain == 0 && ti.clocked && c.ch[1].count) {
            ESP_LOGW(TAG, "chain 2 turned off: a clocked type uses both wires");
            c.ch[1].count = 0;
        }
        return ESP_OK;
    });
}

esp_err_t set_clock_hz(uint32_t hz) {
    if (hz < kMinClockHz || hz > kMaxClockHz) return ESP_ERR_INVALID_ARG;
    return reconfigure([&](Config& c) {
        c.clock_hz = hz;
        return ESP_OK;
    });
}

esp_err_t set_custom_timing(const OneWireTiming& t) {
    auto ok = [](uint16_t ns) { return ns >= 50 && ns <= 10000; };
    if (!ok(t.t0h_ns) || !ok(t.t0l_ns) || !ok(t.t1h_ns) || !ok(t.t1l_ns) || t.reset_us < 10 || t.reset_us > 1000)
        return ESP_ERR_INVALID_ARG;
    return reconfigure([&](Config& c) {
        c.custom = t;
        return ESP_OK;
    });
}

void set_brightness(uint8_t b) {
    Guard g(g_mu);
    g_brightness = b;
    g_dirty = true;
}

esp_err_t set_hw_brightness(uint8_t level) {
    if (level > 31) return ESP_ERR_INVALID_ARG;
    Guard g(g_mu);
    g_cfg.hw_brightness = level;
    g_dirty = true;
    return ESP_OK;
}

void set_current_model(uint16_t ma_per_channel, uint16_t idle_ua_per_led) {
    Guard g(g_mu);
    g_cfg.ma_per_channel = ma_per_channel;
    g_cfg.idle_ua_per_led = idle_ua_per_led;
    g_dirty = true;
}

void set_max_ma(uint32_t ma) {
    Guard g(g_mu);
    g_config_max_ma = ma > NERF_LED_MAX_MA_BATTERY ? NERF_LED_MAX_MA_BATTERY : ma;
    g_dirty = true;
}

void set_usb_present(bool present) {
    Guard g(g_mu);
    g_usb_present = present;
    g_dirty = true;
}

uint16_t count() {
    Guard g(g_mu);
    return total(g_cfg);
}

void set_pixels(uint16_t first, const Rgbw* px, uint16_t n) {
    Guard g(g_mu);
    g_fx.kind = Effect::None;
    for (uint16_t i = 0; i < n && first + i < kMaxTotal; ++i) g_frame[first + i] = px[i];
    g_dirty = true;
    g_manual_until_us = esp_timer_get_time() + kManualHoldUs;
}

bool set_engine_frame(const uint8_t* rgb, uint16_t n) {
    Guard g(g_mu);
    if (g_fx.kind != Effect::None || esp_timer_get_time() < g_manual_until_us) {
        ++g_engine_ignored;
        return false;
    }
    if (n > kMaxTotal) n = kMaxTotal;
    bool changed = false;
    for (uint16_t i = 0; i < n; ++i) {
        Rgbw c{rgb[3 * i], rgb[3 * i + 1], rgb[3 * i + 2], 0};
        Rgbw& o = g_frame[i];
        if (o.r != c.r || o.g != c.g || o.b != c.b || o.w) {
            o = c;
            changed = true;
        }
    }
    ++g_engine_frames;
    if (changed) g_dirty = true;
    return true;
}

void give_way(uint32_t ms) {
    Guard g(g_mu);
    g_manual_until_us = esp_timer_get_time() + static_cast<int64_t>(ms) * 1000;
}

void set_pixel(uint16_t i, Rgbw c) { set_pixels(i, &c, 1); }

void fill(Rgbw c) {
    Guard g(g_mu);
    g_fx.kind = Effect::None;
    for (auto& p : g_frame) p = c;
    g_dirty = true;
    g_manual_until_us = esp_timer_get_time() + kManualHoldUs;
}

void clear() { fill(Rgbw{}); }

void effect_solid(Rgbw c) {
    fx::Params p;
    p.kind = Effect::Solid;
    p.color = c;
    start_effect(p);
}

void effect_rainbow(uint32_t period_ms) {
    fx::Params p;
    p.kind = Effect::Rainbow;
    p.period_ms = period_ms ? period_ms : 1;
    start_effect(p);
}

void effect_chase(Rgbw c, uint32_t lap_ms) {
    fx::Params p;
    p.kind = Effect::Chase;
    p.color = c;
    p.period_ms = lap_ms ? lap_ms : 1;
    start_effect(p);
}

void effect_bar(uint16_t permille, Rgbw c) {
    fx::Params p;
    p.kind = Effect::Bar;
    p.color = c;
    p.value_permille = permille > 1000 ? 1000 : permille;
    start_effect(p);
}

void stop_effect() {
    Guard g(g_mu);
    if (g_fx.kind != Effect::None) memset(g_frame, 0, sizeof g_frame);
    g_fx.kind = Effect::None;
    g_dirty = true;
}

const char* effect_name(Effect e) {
    switch (e) {
        case Effect::None: return "none";
        case Effect::Solid: return "solid";
        case Effect::Rainbow: return "rainbow";
        case Effect::Chase: return "chase";
        case Effect::Bar: return "bar";
    }
    return "?";
}

Status status() {
    Status s = {};
    Guard g(g_mu);
    s.type = g_cfg.ch[0].type;
    s.count = g_cfg.ch[0].count;
    order_to_string(g_cfg.ch[0].order, s.order);
    s.type2 = g_cfg.ch[1].type;
    s.count2 = chain2_count(g_cfg);
    order_to_string(g_cfg.ch[1].order, s.order2);
    s.clock_hz = g_cfg.clock_hz;
    s.clock_real_hz = g_clock_real_hz;
    s.powered = g_powered;
    s.held_on = g_hold;
    s.paused = g_paused.load();
    s.brightness = g_brightness;
    s.hw_brightness = g_cfg.hw_brightness;
    s.ma_per_channel = g_cfg.ma_per_channel;
    s.idle_ua_per_led = g_cfg.idle_ua_per_led;
    s.est_ma = (g_est_ua + 500) / 1000;
    s.want_ma = (g_want_ua + 500) / 1000;
    s.ceiling_ma = ceiling_locked();
    s.config_max_ma = g_config_max_ma;
    s.usb_present = g_usb_present;
    s.limit_permille = static_cast<uint16_t>((static_cast<uint64_t>(g_limit_q16) * 1000 + kQ16One / 2) / kQ16One);
    s.effect = g_fx.kind;
    s.frames = g_frames;
    s.errors = g_errors;
    s.engine_frames = g_engine_frames;
    s.engine_ignored = g_engine_ignored;
    return s;
}

}  // namespace leds

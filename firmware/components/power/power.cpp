// Power: latch confirmation, reset-reason record, ordered turn-off, battery, charger and USB power.
// The rules are in firmware-plan.md section 9 and components/power/README.md.
#include "power/power.h"

#include <atomic>
#include <cinttypes>

#include "board/board.h"
#include "bootloader_common.h"
#include "driver/gpio.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_image_format.h"
#include "esp_log.h"
#include "esp_private/esp_clk.h"
#include "esp_rom_gpio.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hal/gpio_ll.h"
#include "nerf_core/hwtest.h"
#include "nerf_core/json.h"
#include "power_config.h"
#include "power_latch/latch_shared.h"
#include "soc/gpio_sig_map.h"
#include "soc/gpio_struct.h"
#include "soc/rtc.h"
#include "soc/soc.h"
#include "status_led/status_led.h"

static_assert(NERF_LATCH_HINT_BROWNOUT == ESP_RST_BROWNOUT, "IDF reset hint values changed: update latch_shared.h");

namespace power {
namespace {

const char* TAG = "power";

enum class State : uint8_t { Starting, On, Off };

// What init() learned about this boot. Written once in init(), read-only afterwards.
struct BootInfo {
    bool hook_record = false;  // a valid record from the hook
    bool hook_fresh = false;   // ... written during this boot
    bool app_decided = false;  // no fresh record: init() applied the table itself
    uint32_t hw_reason = 0;
    esp_reset_reason_t reason = ESP_RST_UNKNOWN;
    nerf_latch_rule_t rule = NERF_LATCH_RULE_NONE;
    nerf_latch_decision_t decision = NERF_LATCH_RELEASE;
    uint32_t seen = 0;
    uint32_t boot_count = 0;
    uint64_t hook_us = 0;     // RTC time when the hook drove PWR_HOLD (since power-on, for power-on resets)
    uint64_t confirm_us = 0;  // RTC time when init() confirmed PWR_HOLD
    int64_t confirm_app_us = 0;  // esp_timer time of the same moment (since the app started)
    bool flag_at_boot = false;
    bool standby = false;     // turned off while on USB, now restarted: stays off
    uintptr_t rtc_addr = 0;
    uintptr_t rtc_addr_expected = 0;
};
BootInfo g_boot;

struct Snapshot {
    State state = State::Starting;
    bool usb = false;
    Charge charge = Charge::NoUsb;
    int vbat_mv = 0;
    int pin_mv = 0;
    int raw = 0;
    bool under_load = false;
    bool calibrated = false;
    Battery level = Battery::Unknown;
    bool off_reason_set = false;
    OffReason off_reason = OffReason::Test;
    int64_t vbat_age_us = 0;  // esp_timer time of the reading
};

portMUX_TYPE g_lock = portMUX_INITIALIZER_UNLOCKED;
Snapshot g_snap;

std::atomic<bool> g_inited{false};
std::atomic<bool> g_shutting_down{false};
std::atomic<int> g_warn_mv{NERF_VBAT_WARN_MV};
std::atomic<int> g_off_mv{NERF_VBAT_OFF_MV};
std::atomic<int> g_crit_mv{NERF_VBAT_CRIT_MV};

// Listener and hook tables: added under g_lock, read without it.
struct Hook {
    ShutdownHook fn;
    HookStage stage;
};
Hook g_hooks[cfg::kMaxShutdownHooks];
int g_hook_count = 0;  // under g_lock

template <typename Fn, int N>
struct FnTable {
    std::atomic<Fn> fns[N] = {};
    std::atomic<int> n{0};
    bool add(Fn f) {
        if (!f) return false;
        bool ok = false;
        portENTER_CRITICAL(&g_lock);
        int k = n.load(std::memory_order_relaxed);
        if (k < N) {
            fns[k].store(f, std::memory_order_relaxed);
            n.store(k + 1, std::memory_order_release);
            ok = true;
        }
        portEXIT_CRITICAL(&g_lock);
        return ok;
    }
    int size() const { return n.load(std::memory_order_acquire); }
    Fn at(int i) const { return fns[i].load(std::memory_order_relaxed); }
};
FnTable<UsbListener, cfg::kMaxUsbListeners> g_usb_listeners;
FnTable<BatteryListener, cfg::kMaxBatteryListeners> g_bat_listeners;
FnTable<LoadProbe, cfg::kMaxLoadProbes> g_probes;

// ADC: one reader at a time (monitor task and bat.read).
adc_oneshot_unit_handle_t g_adc = nullptr;
adc_cali_handle_t g_cali = nullptr;
adc_channel_t g_adc_chan = ADC_CHANNEL_0;
SemaphoreHandle_t g_adc_mutex = nullptr;
StaticSemaphore_t g_adc_mutex_buf;

// USB and charger polling: one poller at a time (power task, or the off loop).
SemaphoreHandle_t g_poll_mutex = nullptr;
StaticSemaphore_t g_poll_mutex_buf;

uint32_t now_ms() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }

volatile nerf_latch_rtc_t* latch_rtc() {
    return reinterpret_cast<volatile nerf_latch_rtc_t*>(bootloader_common_get_rtc_retain_mem()->custom);
}

Snapshot snap() {
    portENTER_CRITICAL(&g_lock);
    Snapshot s = g_snap;
    portEXIT_CRITICAL(&g_lock);
    return s;
}

// ---- Pins ----

bool read_usb_raw() { return gpio_get_level(pins::USB_PGOOD) == NERF_USB_PRESENT_LEVEL; }
bool read_chg_raw() { return gpio_get_level(pins::CHG_STAT) == NERF_CHARGING_LEVEL; }
bool read_trigger_raw() { return gpio_get_level(pins::TRIG_SENSE) == NERF_TRIG_PRESSED_LEVEL; }

void configure_inputs() {
    gpio_config_t io = {};
    io.pin_bit_mask = (1ULL << NERF_PIN_USB_PGOOD) | (1ULL << NERF_PIN_CHG_STAT) | (1ULL << NERF_PIN_TRIG_SENSE);
    io.mode = GPIO_MODE_INPUT;
    // The dev kit has no external pull-ups; the board has 10k on each.
    io.pull_up_en = NERF_IS_DEVKIT ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE;
    io.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io.intr_type = GPIO_INTR_DISABLE;
    gpio_config(&io);
}

// PWR_HOLD high and latched by the pad hold. The output register is set before the pad is (re)configured, so the
// pin never goes low; if the hook's pad hold is still on, the pad does not change at all.
void hold_high() {
    gpio_set_level(pins::PWR_HOLD, 1);
    gpio_config_t io = {};
    io.pin_bit_mask = 1ULL << NERF_PIN_PWR_HOLD;
    io.mode = GPIO_MODE_INPUT_OUTPUT;  // input too, so the pad can be read back
    io.pull_up_en = GPIO_PULLUP_DISABLE;
    io.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io.intr_type = GPIO_INTR_DISABLE;
    gpio_config(&io);
    gpio_set_level(pins::PWR_HOLD, 1);
    gpio_hold_en(pins::PWR_HOLD);
}

void drop_hold() {
    gpio_set_level(pins::PWR_HOLD, 0);  // takes effect when the hold is released
    gpio_hold_dis(pins::PWR_HOLD);
    gpio_set_level(pins::PWR_HOLD, 0);
}

bool pwr_hold_pad() { return gpio_get_level(pins::PWR_HOLD) != 0; }
bool pwr_hold_latched() { return gpio_ll_is_digital_io_hold(&GPIO, NERF_PIN_PWR_HOLD); }

// Final safety net once the shutdown hooks have run: LED clock and data low before LED_EN low (the LEDs must not
// be fed through their data lines), then the amplifier off. Takes the pins back from any peripheral.
void force_loads_off() {
    const gpio_num_t order[] = {pins::LED_CLK, pins::LED_DATA, pins::LED_EN, pins::AMP_SD};
    for (gpio_num_t p : order) {
        gpio_set_level(p, 0);
        gpio_output_enable(p);  // routes the plain GPIO output to the pad and selects the GPIO function
        gpio_set_level(p, 0);
    }
}

// ---- USB and charger ----

struct PollState {
    bool usb = false;
    int usb_count = 0;  // samples disagreeing with usb
    bool chg = false;
    uint32_t window_start = 0;
    int toggles = 0;
    bool fault = false;
};
PollState g_poll;

Charge charge_from(bool usb, bool chg, bool fault) {
    if (!usb) return Charge::NoUsb;
    if (fault) return Charge::Fault;
    return chg ? Charge::Charging : Charge::Charged;
}

void poll_usb_chg() {
    xSemaphoreTake(g_poll_mutex, portMAX_DELAY);
    PollState& p = g_poll;
    uint32_t t = now_ms();
    bool usb_changed = false;

    bool usb = read_usb_raw();
    if (usb != p.usb) {
        if (++p.usb_count >= cfg::kUsbDebounceSamples) {
            p.usb = usb;
            p.usb_count = 0;
            usb_changed = true;
        }
    } else {
        p.usb_count = 0;
    }

    bool chg = read_chg_raw();
    if (chg != p.chg) {
        p.chg = chg;
        ++p.toggles;
    }
    if (t - p.window_start >= cfg::kChgWindowMs) {
        p.fault = p.usb && p.toggles >= cfg::kChgFaultToggles;
        p.toggles = 0;
        p.window_start = t;
    }

    portENTER_CRITICAL(&g_lock);
    g_snap.usb = p.usb;
    g_snap.charge = charge_from(p.usb, p.chg, p.fault);
    portEXIT_CRITICAL(&g_lock);
    bool usb_now = p.usb;
    xSemaphoreGive(g_poll_mutex);

    if (usb_changed) {
        ESP_LOGI(TAG, "USB power %s", usb_now ? "present" : "removed");
        for (int i = 0, n = g_usb_listeners.size(); i < n; ++i)
            if (UsbListener fn = g_usb_listeners.at(i)) fn(usb_now);
    }
}

// ---- Battery ----

struct Reading {
    bool ok = false;
    int raw = 0;
    int pin_mv = 0;
    int bat_mv = 0;
    bool calibrated = false;
};

esp_err_t adc_init() {
    adc_unit_t unit;
    adc_channel_t chan;
    esp_err_t err = adc_oneshot_io_to_channel(NERF_PIN_VBAT_SENSE, &unit, &chan);
    if (err != ESP_OK) return err;
    if (unit != ADC_UNIT_1 || chan != static_cast<adc_channel_t>(NERF_ADC1_CH_VBAT_SENSE)) {
        ESP_LOGE(TAG, "GPIO%d is ADC%d channel %d, pins.h says ADC1 channel %d", NERF_PIN_VBAT_SENSE,
                 static_cast<int>(unit) + 1, static_cast<int>(chan), NERF_ADC1_CH_VBAT_SENSE);
        return ESP_ERR_INVALID_STATE;
    }
    g_adc_chan = chan;
    adc_oneshot_unit_init_cfg_t ucfg = {};
    ucfg.unit_id = ADC_UNIT_1;
    ucfg.ulp_mode = ADC_ULP_MODE_DISABLE;
    err = adc_oneshot_new_unit(&ucfg, &g_adc);
    if (err != ESP_OK) return err;
    adc_oneshot_chan_cfg_t ccfg = {};
    ccfg.atten = ADC_ATTEN_DB_12;  // about 0 to 3.1 V: half of a 4.2 V cell is 2.1 V
    ccfg.bitwidth = ADC_BITWIDTH_DEFAULT;
    err = adc_oneshot_config_channel(g_adc, g_adc_chan, &ccfg);
    if (err != ESP_OK) return err;
    adc_cali_curve_fitting_config_t cc = {};
    cc.unit_id = ADC_UNIT_1;
    cc.chan = g_adc_chan;
    cc.atten = ADC_ATTEN_DB_12;
    cc.bitwidth = ADC_BITWIDTH_DEFAULT;
    if (adc_cali_create_scheme_curve_fitting(&cc, &g_cali) != ESP_OK) {
        g_cali = nullptr;
        ESP_LOGW(TAG, "no ADC calibration in eFuse: battery readings are rough");
    }
    return ESP_OK;
}

Reading read_battery(int samples) {
    Reading r;
    if (!g_adc) return r;
    if (samples < 1) samples = 1;
    xSemaphoreTake(g_adc_mutex, portMAX_DELAY);
    int64_t sum = 0;
    int got = 0;
    for (int i = 0; i < samples; ++i) {
        int raw;
        if (adc_oneshot_read(g_adc, g_adc_chan, &raw) == ESP_OK) {
            sum += raw;
            ++got;
        }
    }
    if (got > 0) {
        r.raw = static_cast<int>(sum / got);
        if (g_cali && adc_cali_raw_to_voltage(g_cali, r.raw, &r.pin_mv) == ESP_OK) {
            r.calibrated = true;
        } else {
            r.pin_mv = r.raw * 3100 / 4095;  // rough: 12 dB attenuation, 12 bits
        }
        r.bat_mv = static_cast<int>(static_cast<float>(r.pin_mv) * NERF_VBAT_DIVIDER + 0.5f);
        r.ok = true;
    }
    xSemaphoreGive(g_adc_mutex);
    return r;
}

void store_reading(const Reading& r, bool under_load) {
    if (!r.ok) return;
    portENTER_CRITICAL(&g_lock);
    g_snap.vbat_mv = r.bat_mv;
    g_snap.pin_mv = r.pin_mv;
    g_snap.raw = r.raw;
    g_snap.calibrated = r.calibrated;
    g_snap.under_load = under_load;
    g_snap.vbat_age_us = esp_timer_get_time();
    portEXIT_CRITICAL(&g_lock);
}

void set_level(Battery level, int mv) {
    portENTER_CRITICAL(&g_lock);
    bool changed = g_snap.level != level;
    g_snap.level = level;
    portEXIT_CRITICAL(&g_lock);
    if (!changed) return;
    ESP_LOGI(TAG, "battery %s (%d mV)", to_string(level), mv);
    for (int i = 0, n = g_bat_listeners.size(); i < n; ++i)
        if (BatteryListener fn = g_bat_listeners.at(i)) fn(level, mv);
}

bool loads_quiet() {
    for (int i = 0, n = g_probes.size(); i < n; ++i)
        if (LoadProbe fn = g_probes.at(i); fn && fn()) return false;
    return true;
}

// The low-battery monitor never turns the board off on the dev kit or while USB is present.
constexpr bool kMonitorEnabled = !NERF_IS_DEVKIT;

struct Monitor {
    uint32_t next_ms = 0;
    uint32_t busy_since = 0;  // 0: not waiting for quiet
    int low_count = 0;
    bool sensor_fault_logged = false;
};
Monitor g_mon;

// One monitor step. Returns the delay until the next one.
uint32_t battery_step() {
    uint32_t t = now_ms();
    bool quiet = loads_quiet();
    if (!quiet) {
        if (g_mon.busy_since == 0) g_mon.busy_since = t ? t : 1;
        if (t - g_mon.busy_since < cfg::kBatQuietMaxWaitMs) return cfg::kBatQuietRetryMs;
    }
    g_mon.busy_since = 0;

    Reading r = read_battery(cfg::kBatSamples);
    store_reading(r, !quiet);
    if (!r.ok) return cfg::kBatPeriodMs;
    const int warn = g_warn_mv.load(), off = g_off_mv.load(), crit = g_crit_mv.load();

    if (snap().usb) {  // charging: the voltage reads high and the board cannot turn off anyway
        g_mon.low_count = 0;
        if (quiet) set_level(r.bat_mv < warn ? Battery::Warn : Battery::Ok, r.bat_mv);
        return cfg::kBatPeriodMs;
    }
    if (r.bat_mv < cfg::kBatSensorFaultMv) {
        if (!g_mon.sensor_fault_logged) ESP_LOGE(TAG, "battery reads %d mV on battery power: divider fault?", r.bat_mv);
        g_mon.sensor_fault_logged = true;
        return cfg::kBatPeriodMs;
    }

    if (r.bat_mv < crit) {
        // Confirm quickly: under load, waiting is what empties the cell.
        int below = 1;
        for (int i = 1; i < cfg::kBatConfirm; ++i) {
            vTaskDelay(pdMS_TO_TICKS(cfg::kBatCritConfirmGapMs));
            Reading again = read_battery(cfg::kBatSamples);
            if (again.ok && again.bat_mv < crit && again.bat_mv >= cfg::kBatSensorFaultMv) ++below;
        }
        if (below >= cfg::kBatConfirm) {
            set_level(Battery::Critical, r.bat_mv);
            if (kMonitorEnabled) shutdown(OffReason::CriticalBattery);
        }
        return cfg::kBatPeriodMs;
    }
    if (!quiet) return cfg::kBatPeriodMs;  // resting thresholds need a resting reading

    if (r.bat_mv < off) {
        if (++g_mon.low_count >= cfg::kBatConfirm) {
            set_level(Battery::Low, r.bat_mv);
            if (kMonitorEnabled) shutdown(OffReason::LowBattery);
        }
        return cfg::kBatPeriodMs;
    }
    g_mon.low_count = 0;
    Battery cur = snap().level;
    if (r.bat_mv < warn) {
        set_level(Battery::Warn, r.bat_mv);
    } else if (r.bat_mv >= warn + cfg::kBatHysteresisMv || cur == Battery::Unknown || cur == Battery::Low ||
               cur == Battery::Critical) {
        set_level(Battery::Ok, r.bat_mv);
    }
    return cfg::kBatPeriodMs;
}

void power_task(void*) {
    TickType_t last = xTaskGetTickCount();
    g_mon.next_ms = now_ms() + cfg::kBatFirstMs;
    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(cfg::kPollMs));
        if (snap().state == State::Off) continue;  // the off loop polls for itself
        poll_usb_chg();
        uint32_t t = now_ms();
        if (static_cast<int32_t>(t - g_mon.next_ms) >= 0) g_mon.next_ms = now_ms() + battery_step();
    }
}

// ---- Off ----

void set_state(State s) {
    portENTER_CRITICAL(&g_lock);
    g_snap.state = s;
    portEXIT_CRITICAL(&g_lock);
}

[[noreturn]] void wake() {
    ESP_LOGW(TAG, "trigger pressed while off: turning back on (restart)");
    nerf_latch_flag_write(latch_rtc(), false);
    hold_high();
    esp_restart();
}

// The off state: PWR_HOLD low, the flag set, every load off. Without USB the power goes within about 100 ms. With
// USB the board stays here (standby), showing the charge state, until USB is removed or the trigger is pressed.
[[noreturn]] void off_loop() {
    set_state(State::Off);
    status_led::init();
    Charge shown = Charge::Fault;
    bool first = true;
    bool armed = false;
    uint32_t released_since = 0, pressed_since = 0;
    bool was_pressed = read_trigger_raw();
    released_since = pressed_since = now_ms();
    for (;;) {
        poll_usb_chg();
        Charge c = snap().charge;
        if (first || c != shown) {
            switch (c) {
                case Charge::Charging: status_led::pattern(status_led::Pattern::Slow); break;
                case Charge::Charged: status_led::pattern(status_led::Pattern::On); break;
                case Charge::Fault: status_led::pattern(status_led::Pattern::Fast); break;
                case Charge::NoUsb: status_led::pattern(status_led::Pattern::Off); break;
            }
            shown = c;
            first = false;
        }
        if (cfg::kWakeOnTrigger) {
            uint32_t t = now_ms();
            bool p = read_trigger_raw();
            if (p != was_pressed) {
                was_pressed = p;
                if (p) pressed_since = t; else released_since = t;
            }
            if (!p && t - released_since >= cfg::kWakeReleasedMs) armed = true;
            if (p && armed && t - pressed_since >= cfg::kWakePressedMs) wake();
        }
        vTaskDelay(pdMS_TO_TICKS(cfg::kPollMs));
    }
}

// Off at start-up: the hook let go of PWR_HOLD, or the board was turned off while on USB.
[[noreturn]] void off_at_boot(const char* why) {
    ESP_LOGW(TAG, "staying off: %s", why);
    nerf_latch_flag_write(latch_rtc(), true);
    force_loads_off();
    drop_hold();
    off_loop();
}

void wait_trigger_released(uint32_t timeout_ms) {
    uint32_t start = now_ms(), released_at = 0;
    bool told = false;
    for (;;) {
        uint32_t t = now_ms();
        if (read_trigger_raw()) {
            released_at = 0;
            if (!told) ESP_LOGW(TAG, "waiting for the trigger to be released");
            told = true;
        } else {
            if (released_at == 0) released_at = t ? t : 1;
            if (t - released_at >= cfg::kTrigReleaseStableMs) return;
        }
        if (timeout_ms && t - start >= timeout_ms) {
            ESP_LOGW(TAG, "trigger still pressed after %" PRIu32 " ms: turning off anyway", timeout_ms);
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

// ---- Status and commands ----

const char* rule_name(nerf_latch_rule_t r) {
    switch (r) {
        case NERF_LATCH_RULE_POWER_ON: return "power_on";
        case NERF_LATCH_RULE_NORMAL_RESET: return "normal_reset";
        case NERF_LATCH_RULE_BROWNOUT: return "brownout";
        case NERF_LATCH_RULE_SHUTTING_DOWN: return "shutting_down";
        default: return "none";
    }
}

const char* reset_name(esp_reset_reason_t r) {
    switch (r) {
        case ESP_RST_POWERON: return "poweron";
        case ESP_RST_EXT: return "ext";
        case ESP_RST_SW: return "sw";
        case ESP_RST_PANIC: return "panic";
        case ESP_RST_INT_WDT: return "int_wdt";
        case ESP_RST_TASK_WDT: return "task_wdt";
        case ESP_RST_WDT: return "wdt";
        case ESP_RST_DEEPSLEEP: return "deepsleep";
        case ESP_RST_BROWNOUT: return "brownout";
        case ESP_RST_SDIO: return "sdio";
        case ESP_RST_USB: return "usb";
        case ESP_RST_JTAG: return "jtag";
        case ESP_RST_EFUSE: return "efuse";
        case ESP_RST_PWR_GLITCH: return "pwr_glitch";
        case ESP_RST_CPU_LOCKUP: return "cpu_lockup";
        default: return "unknown";
    }
}

const char* state_name(State s) {
    switch (s) {
        case State::Starting: return "starting";
        case State::On: return "on";
        case State::Off: return "off";
    }
    return "?";
}

uint64_t ticks_to_us(uint64_t ticks) { return rtc_time_slowclk_to_us(ticks, esp_clk_slowclk_cal_get()); }

void write_status(hwtest::JsonWriter& w) {
    Snapshot s = snap();
    const BootInfo& b = g_boot;
    w.begin_object()
        .kv("state", state_name(s.state))
        .kv("vbat_mv", s.vbat_mv)
        .kv("vbat_under_load", s.under_load)
        .kv("battery", to_string(s.level))
        .kv("usb", s.usb)
        .kv("charging", s.charge == Charge::Charging)
        .kv("charge", to_string(s.charge))
        .kv("reset", reset_name(b.reason))
        .kv("hw_reset", static_cast<int>(b.hw_reason))
        .kv("monitor", kMonitorEnabled);
    w.key("latch")
        .begin_object()
        .kv("hook", b.hook_fresh)
        .kv("rule", rule_name(b.rule))
        .kv("decision", b.decision == NERF_LATCH_HOLD ? "hold" : "release")
        .kv("trigger", (b.seen & NERF_LATCH_SEEN_TRIGGER) != 0)
        .kv("usb", (b.seen & NERF_LATCH_SEEN_USB) != 0)
        .kv("flag", (b.seen & NERF_LATCH_SEEN_FLAG) != 0)
        .kv("hook_ms", static_cast<double>(b.hook_us) / 1000.0, 1)
        .kv("confirm_ms", static_cast<double>(b.confirm_us) / 1000.0, 1)
        .end_object();
    if (s.off_reason_set) w.kv("off_reason", to_string(s.off_reason));
    w.end_object();
}

hwtest::Result cmd_boot(hwtest::Context& c) {
    const BootInfo& b = g_boot;
    c.printf("reset: %s (hardware code 0x%02" PRIx32 ")\n", reset_name(b.reason), b.hw_reason);
    if (b.hook_fresh) {
        c.printf("bootloader hook: rule %s -> %s PWR_HOLD\n", rule_name(b.rule),
                 b.decision == NERF_LATCH_HOLD ? "HOLD" : "RELEASE");
        c.printf("  saw: trigger %s, USB %s, flag %s, brownout hint %s%s%s\n",
                 (b.seen & NERF_LATCH_SEEN_TRIGGER) ? "pressed" : "released",
                 (b.seen & NERF_LATCH_SEEN_USB) ? "present" : "absent", (b.seen & NERF_LATCH_SEEN_FLAG) ? "set" : "clear",
                 (b.seen & NERF_LATCH_SEEN_HINT_BO) ? "yes" : "no",
                 (b.seen & NERF_LATCH_SEEN_RTC_LOST) ? ", RTC memory was lost (first power-up)" : "",
                 (b.seen & NERF_LATCH_SEEN_DEVKIT) ? ", dev kit build" : "");
        c.printf("  PWR_HOLD driven at %.1f ms after power-on (RTC slow clock, about +-5 %%; meaningful after power-on"
                 " or RESET only)\n",
                 static_cast<double>(b.hook_us) / 1000.0);
        c.printf("  hook runs since RTC memory was lost: %" PRIu32 "\n", b.boot_count);
    } else if (b.hook_record) {
        c.printf("bootloader hook: record is from an earlier boot (hook did not run this time)\n");
    } else {
        c.printf("bootloader hook: no record. Is the bootloader with the hook flashed? (idf.py flash writes it;"
                 " app-only updates do not)\n");
    }
    if (b.app_decided)
        c.printf("app applied the table itself: rule %s -> %s\n", rule_name(b.rule),
                 b.decision == NERF_LATCH_HOLD ? "HOLD" : "RELEASE");
    c.printf("app confirmed PWR_HOLD at %.1f ms after power-on, %.1f ms after the app started\n",
             static_cast<double>(b.confirm_us) / 1000.0, static_cast<double>(b.confirm_app_us) / 1000.0);
    bool pad = pwr_hold_pad(), latched = pwr_hold_latched();
    c.printf("PWR_HOLD (GPIO%d) now: pad reads %s, pad hold %s\n", NERF_PIN_PWR_HOLD, pad ? "high" : "low",
             latched ? "on" : "off");
    c.printf("flag at boot: %s; flag now: %s\n", b.flag_at_boot ? "set" : "clear",
             nerf_latch_flag_is_set(latch_rtc()) ? "set" : "clear");
    bool addr_ok = b.rtc_addr == b.rtc_addr_expected;
    c.printf("RTC record at 0x%08x (bootloader uses 0x%08x): %s\n", static_cast<unsigned>(b.rtc_addr),
             static_cast<unsigned>(b.rtc_addr_expected), addr_ok ? "same" : "DIFFERENT");
    bool ok = b.hook_fresh && addr_ok && (NERF_IS_DEVKIT || (pad && latched));
    return ok ? hwtest::Result::Pass : hwtest::Result::Fail;
}

hwtest::Result cmd_status(hwtest::Context& c) {
    Snapshot s = snap();
    c.printf("state %s; PWR_HOLD pad %s, hold %s\n", state_name(s.state), pwr_hold_pad() ? "high" : "low",
             pwr_hold_latched() ? "on" : "off");
    if (s.vbat_age_us) {
        c.printf("battery %d mV (%s, pin %d mV, raw %d, %s, %lld s ago), level %s\n", s.vbat_mv,
                 s.under_load ? "under load" : "resting", s.pin_mv, s.raw, s.calibrated ? "calibrated" : "UNCALIBRATED",
                 static_cast<long long>((esp_timer_get_time() - s.vbat_age_us) / 1000000), to_string(s.level));
    } else {
        c.printf("battery: no reading yet\n");
    }
    c.printf("thresholds: warn %d, off %d, critical %d mV; monitor %s\n", g_warn_mv.load(), g_off_mv.load(),
             g_crit_mv.load(), kMonitorEnabled ? "on (never turns off on USB)" : "off (dev kit)");
    c.printf("USB %s, charger %s\n", s.usb ? "present" : "absent", to_string(s.charge));
    int hooks;
    portENTER_CRITICAL(&g_lock);
    hooks = g_hook_count;
    portEXIT_CRITICAL(&g_lock);
    c.printf("shutdown hooks %d, USB listeners %d, battery listeners %d, load probes %d\n", hooks,
             g_usb_listeners.size(), g_bat_listeners.size(), g_probes.size());
    return hwtest::Result::Info;
}

hwtest::Result cmd_bat(hwtest::Context& c) {
    long n = c.arg_int(1, cfg::kBatSamples);
    if (n < 1 || n > 1024) {
        c.printf("usage: bat.read [samples 1..1024]\n");
        return hwtest::Result::Fail;
    }
    if (!g_adc) {
        c.printf("battery ADC not started\n");
        return hwtest::Result::Fail;
    }
    Reading r = read_battery(static_cast<int>(n));
    if (!r.ok) {
        c.printf("ADC read failed\n");
        return hwtest::Result::Fail;
    }
    store_reading(r, !loads_quiet());
    c.printf("VBAT_SENSE (GPIO%d, ADC1 ch %d): raw %d, %d mV at the pin (%s), battery %d mV (x%.1f)\n",
             NERF_PIN_VBAT_SENSE, static_cast<int>(g_adc_chan), r.raw, r.pin_mv,
             r.calibrated ? "calibrated" : "UNCALIBRATED", r.bat_mv, static_cast<double>(NERF_VBAT_DIVIDER));
    bool plausible = r.bat_mv >= cfg::kBatPlausibleMinMv && r.bat_mv <= cfg::kBatPlausibleMaxMv;
    if (!plausible && NERF_IS_DEVKIT) {
        c.printf("outside %d..%d mV: no battery divider on the dev kit?\n", cfg::kBatPlausibleMinMv,
                 cfg::kBatPlausibleMaxMv);
        return hwtest::Result::Skip;
    }
    if (!plausible) c.printf("outside the plausible %d..%d mV\n", cfg::kBatPlausibleMinMv, cfg::kBatPlausibleMaxMv);
    return plausible ? hwtest::Result::Pass : hwtest::Result::Fail;
}

hwtest::Result cmd_chg(hwtest::Context& c) {
    poll_usb_chg();
    Snapshot s = snap();
    c.printf("USB_PGOOD (GPIO%d) reads %d: USB %s\n", NERF_PIN_USB_PGOOD, gpio_get_level(pins::USB_PGOOD),
             s.usb ? "present" : "absent");
    c.printf("CHG_STAT (GPIO%d) reads %d: charger %s\n", NERF_PIN_CHG_STAT, gpio_get_level(pins::CHG_STAT),
             to_string(s.charge));
    if (NERF_IS_DEVKIT) c.printf("dev kit: both pins have internal pull-ups; unwired they read 1 (no USB)\n");
    return hwtest::Result::Info;
}

hwtest::Result cmd_off(hwtest::Context& c) {
    c.printf("turning off: shutdown hooks, then release the trigger. On USB the board stays in standby (charge state"
             " on the status LED). A fresh trigger press turns it back on. No result line follows.\n");
    vTaskDelay(pdMS_TO_TICKS(50));  // let the text out
    shutdown(OffReason::Test);
}

hwtest::Result cmd_hold(hwtest::Context& c) {
    long v = c.arg_int(1, -1);
    if (v != 0 && v != 1) {
        c.printf("usage: pwr.hold <0|1>\n");
        return hwtest::Result::Fail;
    }
    if (!NERF_IS_DEVKIT && !snap().usb) {
        c.printf("refused: on battery alone, PWR_HOLD low turns the board off without the turn-off order. Connect USB"
                 " (which keeps the board on), or use pwr.off.\n");
        return hwtest::Result::Skip;
    }
    if (v == 0) {
        // Set the flag first, as a real turn-off does: a reset while PWR_HOLD is low must not hold without USB.
        nerf_latch_flag_write(latch_rtc(), true);
        drop_hold();
        c.printf("PWR_HOLD low, pad hold off; \"shutting down\" flag set. USB keeps the board on; removing USB now"
                 " turns it off. pwr.hold 1 undoes this.\n");
        c.printf("ask: does GPIO%d measure 0 V?\n", NERF_PIN_PWR_HOLD);
    } else {
        hold_high();
        nerf_latch_flag_write(latch_rtc(), false);
        c.printf("PWR_HOLD high, pad hold on; flag clear. Pad reads %s.\n", pwr_hold_pad() ? "high" : "low");
        c.printf("ask: does GPIO%d measure about 3.3 V (VDD_SPI on the N16R8)?\n", NERF_PIN_PWR_HOLD);
    }
    return hwtest::Result::Info;
}

void register_commands() {
    hwtest::add({"pwr.boot", "", "Reset reason and what the bootloader hook decided, and when", cmd_boot,
                 hwtest::kAuto});
    hwtest::add({"pwr.status", "", "Power state, battery, USB, charger, PWR_HOLD", cmd_status, hwtest::kAuto});
    hwtest::add({"bat.read", "[samples]", "Read the battery now; passes if plausible (skips on the dev kit)", cmd_bat,
                 hwtest::kAuto});
    hwtest::add({"chg.status", "", "USB power and charger pins", cmd_chg, hwtest::kAuto});
    hwtest::add({"pwr.hold", "<0|1>", "Drive PWR_HOLD directly (USB or dev kit only), to measure GPIO47", cmd_hold,
                 hwtest::kInteractive});
    hwtest::add({"pwr.off", "", "Turn off in order (standby on USB). Never returns", cmd_off,
                 hwtest::kDestructive});
    hwtest::add_status("power", write_status);
}

// Reads the hook's record and works out what this boot is.
void read_boot_record(uint64_t now_ticks) {
    BootInfo& b = g_boot;
    volatile nerf_latch_rtc_t* rtc = latch_rtc();
    b.rtc_addr = reinterpret_cast<uintptr_t>(bootloader_common_get_rtc_retain_mem());
    b.rtc_addr_expected = SOC_RTC_DRAM_HIGH - ((sizeof(rtc_retain_mem_t) + 7) & ~static_cast<size_t>(7));
    b.hw_reason = static_cast<uint32_t>(esp_rom_get_reset_reason(0));
    b.reason = esp_reset_reason();
    b.flag_at_boot = nerf_latch_flag_is_set(rtc);
    b.hook_record = nerf_latch_rec_valid(rtc);
    if (b.hook_record) {
        uint32_t info = rtc->info;
        uint64_t ticks = (static_cast<uint64_t>(rtc->rtc_ticks_hi) << 32) | rtc->rtc_ticks_lo;
        uint64_t age_us = now_ticks >= ticks ? ticks_to_us(now_ticks - ticks) : UINT64_MAX;
        b.hook_fresh = (info & 0xFFu) == (b.hw_reason & 0xFFu) && age_us < cfg::kHookFreshMs * 1000ULL;
        if (b.hook_fresh) {
            b.rule = static_cast<nerf_latch_rule_t>((info >> 8) & 0xFFu);
            b.decision = static_cast<nerf_latch_decision_t>((info >> 16) & 0xFFu);
            b.seen = (info >> 24) & 0xFFu;
            b.boot_count = rtc->boot_count;
            b.hook_us = ticks_to_us(ticks);
        }
    }
}

}  // namespace

esp_err_t init() {
    if (g_inited.load()) return ESP_OK;
    const uint64_t now_ticks = rtc_time_get();
    g_adc_mutex = xSemaphoreCreateMutexStatic(&g_adc_mutex_buf);
    g_poll_mutex = xSemaphoreCreateMutexStatic(&g_poll_mutex_buf);

    configure_inputs();
    read_boot_record(now_ticks);
    BootInfo& b = g_boot;
    if (b.rtc_addr != b.rtc_addr_expected)
        ESP_LOGE(TAG, "RTC record at 0x%08x, bootloader uses 0x%08x: the flag cannot reach the bootloader",
                 static_cast<unsigned>(b.rtc_addr), static_cast<unsigned>(b.rtc_addr_expected));

    // Start USB and charger state from the pins as they are now.
    g_poll.usb = read_usb_raw();
    g_poll.chg = read_chg_raw();
    g_poll.window_start = now_ms();
    portENTER_CRITICAL(&g_lock);
    g_snap.usb = g_poll.usb;
    g_snap.charge = charge_from(g_poll.usb, g_poll.chg, false);
    portEXIT_CRITICAL(&g_lock);

    bool trigger_seen;
    if (b.hook_fresh) {
        trigger_seen = b.seen & NERF_LATCH_SEEN_TRIGGER;
    } else {
        // No record from this boot (old bootloader, or the hook did not run): apply the table here, late.
        bool trig = read_trigger_raw(), usb = g_poll.usb;
        b.app_decided = true;
        b.rule = nerf_latch_rule(b.hw_reason, b.reason == ESP_RST_BROWNOUT, b.flag_at_boot);
        b.decision = nerf_latch_decide(b.rule, trig, usb);
        b.seen = (trig ? NERF_LATCH_SEEN_TRIGGER : 0) | (usb ? NERF_LATCH_SEEN_USB : 0) |
                 (b.flag_at_boot ? NERF_LATCH_SEEN_FLAG : 0);
        trigger_seen = trig;
        ESP_LOGE(TAG, "no fresh record from the bootloader hook: decided late in the app (%s -> %s)",
                 rule_name(b.rule), b.decision == NERF_LATCH_HOLD ? "hold" : "release");
    }
    // Held, but the board was turned off and nobody pressed the trigger: the hold came from USB alone. Stay off.
    b.standby = b.decision == NERF_LATCH_HOLD && b.flag_at_boot &&
                !(b.rule == NERF_LATCH_RULE_POWER_ON && trigger_seen);

    if (NERF_IS_DEVKIT) {
        if (b.decision != NERF_LATCH_HOLD || b.standby)
            ESP_LOGW(TAG, "dev kit: the board would stay off here (%s, %s); running anyway", rule_name(b.rule),
                     b.standby ? "standby" : "release");
        hold_high();
        nerf_latch_flag_write(latch_rtc(), false);
    } else if (b.decision != NERF_LATCH_HOLD) {
        off_at_boot("the reset-reason table says do not hold");
    } else if (b.standby) {
        off_at_boot("turned off while on USB (standby)");
    } else {
        hold_high();
        nerf_latch_flag_write(latch_rtc(), false);
    }
    b.confirm_us = ticks_to_us(rtc_time_get());
    b.confirm_app_us = esp_timer_get_time();
    set_state(State::On);
    ESP_LOGI(TAG, "PWR_HOLD confirmed (%s, %s): hook at %.1f ms, app at %.1f ms after power-on", reset_name(b.reason),
             rule_name(b.rule), static_cast<double>(b.hook_us) / 1000.0, static_cast<double>(b.confirm_us) / 1000.0);

    // Battery before any load is on (section 9, start-up step 2).
    esp_err_t adc_err = adc_init();
    if (adc_err == ESP_OK) {
        Reading r = read_battery(cfg::kBatSamples);
        store_reading(r, false);
        if (r.ok && kMonitorEnabled && !g_poll.usb && r.bat_mv >= cfg::kBatSensorFaultMv &&
            r.bat_mv < g_off_mv.load()) {
            ESP_LOGW(TAG, "battery %d mV at start-up, below %d mV: turning off", r.bat_mv, g_off_mv.load());
            portENTER_CRITICAL(&g_lock);
            g_snap.level = Battery::Low;
            portEXIT_CRITICAL(&g_lock);
            shutdown(OffReason::LowBattery);
        }
    } else {
        ESP_LOGE(TAG, "battery ADC: %s", esp_err_to_name(adc_err));
    }

    if (xTaskCreatePinnedToCore(power_task, "power", cfg::kTaskStack, nullptr, cfg::kTaskPriority, nullptr,
                                cfg::kTaskCore) != pdPASS)
        return ESP_ERR_NO_MEM;
    register_commands();
    g_inited.store(true);
    return adc_err;
}

void shutdown(OffReason reason) {
    bool expected = false;
    if (!g_shutting_down.compare_exchange_strong(expected, true)) {
        for (;;) vTaskDelay(portMAX_DELAY);  // already turning off
    }
    ESP_LOGW(TAG, "turning off: %s", to_string(reason));
    portENTER_CRITICAL(&g_lock);
    g_snap.off_reason = reason;
    g_snap.off_reason_set = true;
    Hook hooks[cfg::kMaxShutdownHooks];
    int n = g_hook_count;
    for (int i = 0; i < n; ++i) hooks[i] = g_hooks[i];
    portEXIT_CRITICAL(&g_lock);

    // 1-3: sound, then lights, then files, then the rest.
    for (int stage = 0; stage <= static_cast<int>(HookStage::Other); ++stage)
        for (int i = 0; i < n; ++i)
            if (static_cast<int>(hooks[i].stage) == stage) hooks[i].fn();
    force_loads_off();

    bool battery = reason == OffReason::LowBattery || reason == OffReason::CriticalBattery;
    if (battery) {
        status_led::init();
        status_led::blink_code(reason == OffReason::CriticalBattery ? status_led::code::kBatteryCritical
                                                                    : status_led::code::kBatteryLow,
                               false);
    }
    // 4: never drop PWR_HOLD while the trigger is pressed: the board would stay on and look stuck.
    wait_trigger_released(reason == OffReason::CriticalBattery ? cfg::kCriticalReleaseTimeoutMs : 0);
    while (battery && status_led::busy()) vTaskDelay(pdMS_TO_TICKS(50));  // let the code finish

    // 5: flag first, so a reset from here on does not hold without USB; then let go.
    nerf_latch_flag_write(latch_rtc(), true);
    drop_hold();
    ESP_LOGW(TAG, "PWR_HOLD low%s", snap().usb ? ": USB keeps the board on (standby)" : "");
    // 6: keep everything off; never restart by ourselves.
    off_loop();
}

bool add_shutdown_hook(ShutdownHook fn, HookStage stage) {
    if (!fn) return false;
    bool ok = false;
    portENTER_CRITICAL(&g_lock);
    if (g_hook_count < cfg::kMaxShutdownHooks) {
        g_hooks[g_hook_count++] = {fn, stage};
        ok = true;
    }
    portEXIT_CRITICAL(&g_lock);
    if (!ok) ESP_LOGE(TAG, "shutdown hook table full");
    return ok;
}

bool usb_present() { return snap().usb; }
bool add_usb_listener(UsbListener fn) { return g_usb_listeners.add(fn); }
Charge charge_state() { return snap().charge; }
int battery_mv() { return snap().vbat_mv; }
Battery battery_level() { return snap().level; }
bool add_battery_listener(BatteryListener fn) { return g_bat_listeners.add(fn); }
bool add_load_probe(LoadProbe fn) { return g_probes.add(fn); }

void raise_thresholds(int warn_mv, int off_mv, int critical_mv) {
    auto raise = [](std::atomic<int>& v, int floor, int want) { v.store(want > floor ? want : floor); };
    raise(g_warn_mv, NERF_VBAT_WARN_MV, warn_mv);
    raise(g_off_mv, NERF_VBAT_OFF_MV, off_mv);
    raise(g_crit_mv, NERF_VBAT_CRIT_MV, critical_mv);
}

const char* to_string(OffReason r) {
    switch (r) {
        case OffReason::ModeButton: return "mode_button";
        case OffReason::Idle: return "idle";
        case OffReason::LowBattery: return "low_battery";
        case OffReason::CriticalBattery: return "critical_battery";
        case OffReason::Remote: return "remote";
        case OffReason::Test: return "test";
        case OffReason::Profile: return "profile";
    }
    return "?";
}

const char* to_string(Charge c) {
    switch (c) {
        case Charge::NoUsb: return "no_usb";
        case Charge::Charging: return "charging";
        case Charge::Charged: return "charged";
        case Charge::Fault: return "fault";
    }
    return "?";
}

const char* to_string(Battery b) {
    switch (b) {
        case Battery::Unknown: return "unknown";
        case Battery::Ok: return "ok";
        case Battery::Warn: return "warn";
        case Battery::Low: return "low";
        case Battery::Critical: return "critical";
    }
    return "?";
}

}  // namespace power

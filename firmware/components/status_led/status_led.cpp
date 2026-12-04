// Red status LED: steady levels, blink codes and patterns on a 50 ms esp_timer tick that runs only while a pattern
// is active.
#include "status_led/status_led.h"

#include <atomic>

#include "board/board.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nerf_core/hwtest.h"
#include "nerf_core/json.h"

namespace status_led {
namespace {

const char* TAG = "status_led";

constexpr uint32_t kTickMs = 50;
// Blink code timing, in ticks.
constexpr int kFlashOn = 4;   // 200 ms
constexpr int kFlashOff = 4;  // 200 ms
constexpr int kCodeGap = 20;  // 1 s after the last flash
constexpr int kSlowHalf = 20;
constexpr int kFastHalf = 2;

enum class Mode : uint8_t { Off, On, Code, Slow, Fast };

struct State {
    Mode mode = Mode::Off;
    uint8_t code = 0;
    bool repeat = false;
    int phase = 0;
    bool level = false;
};

portMUX_TYPE g_lock = portMUX_INITIALIZER_UNLOCKED;
State g_state;
esp_timer_handle_t g_timer = nullptr;
std::atomic<bool> g_ready{false};

void write_level(bool on) { gpio_set_level(pins::STATUS_LED, on ? 1 : 0); }

int code_cycle(uint8_t n) { return n * (kFlashOn + kFlashOff) + kCodeGap; }

bool animated(Mode m) { return m == Mode::Code || m == Mode::Slow || m == Mode::Fast; }

// Level for the current phase. Called with the lock held.
bool level_for(const State& s) {
    switch (s.mode) {
        case Mode::On: return true;
        case Mode::Code: {
            int flashes = s.code * (kFlashOn + kFlashOff);
            return s.phase < flashes && (s.phase % (kFlashOn + kFlashOff)) < kFlashOn;
        }
        case Mode::Slow: return (s.phase % (2 * kSlowHalf)) < kSlowHalf;
        case Mode::Fast: return (s.phase % (2 * kFastHalf)) < kFastHalf;
        case Mode::Off:
        default: return false;
    }
}

void on_tick(void*) {
    portENTER_CRITICAL(&g_lock);
    State& s = g_state;
    if (s.mode == Mode::Code || s.mode == Mode::Slow || s.mode == Mode::Fast) {
        ++s.phase;
        if (s.mode == Mode::Code && s.phase >= code_cycle(s.code)) {
            if (s.repeat) {
                s.phase = 0;
            } else {
                s.mode = Mode::Off;
            }
        }
        s.level = level_for(s);
        write_level(s.level);
    }
    // A run-once code ended. Stopped under the lock, so it cannot race a new pattern's start in apply().
    if (!animated(s.mode)) esp_timer_stop(g_timer);
    portEXIT_CRITICAL(&g_lock);
}

void apply(Mode mode, uint8_t code, bool repeat) {
    if (!g_ready.load()) {
        ESP_LOGW(TAG, "used before init");
        return;
    }
    portENTER_CRITICAL(&g_lock);
    g_state.mode = mode;
    g_state.code = code;
    g_state.repeat = repeat;
    g_state.phase = 0;
    g_state.level = level_for(g_state);
    write_level(g_state.level);
    // esp_timer start and stop take only a spinlock, so they may run inside this one. Restarting makes the first
    // step a full tick long. An error from stop only means "not running".
    esp_timer_stop(g_timer);
    if (animated(mode)) esp_timer_start_periodic(g_timer, kTickMs * 1000);
    portEXIT_CRITICAL(&g_lock);
}

const char* mode_name(Mode m) {
    switch (m) {
        case Mode::Off: return "off";
        case Mode::On: return "on";
        case Mode::Code: return "code";
        case Mode::Slow: return "slow";
        case Mode::Fast: return "fast";
    }
    return "?";
}

void write_status(hwtest::JsonWriter& w) {
    portENTER_CRITICAL(&g_lock);
    State s = g_state;
    portEXIT_CRITICAL(&g_lock);
    w.begin_object()
        .kv("mode", mode_name(s.mode))
        .kv("code", static_cast<int>(s.code))
        .kv("repeat", s.repeat)
        .kv("lit", s.level)
        .end_object();
}

hwtest::Result cmd_set(hwtest::Context& c) {
    long on = c.arg_int(1, -1);
    if (on != 0 && on != 1) {
        c.printf("usage: sled.set <0|1>\n");
        return hwtest::Result::Fail;
    }
    set(on == 1);
    c.printf("status LED (GPIO%d) set %s\n", NERF_PIN_STATUS_LED, on ? "on" : "off");
    c.printf("ask: is the red status LED %s?\n", on ? "lit" : "dark");
    return hwtest::Result::Info;
}

hwtest::Result cmd_blink(hwtest::Context& c) {
    long n = c.arg_int(1, -1);
    const char* mode = c.arg(2, "");
    bool rep = mode[0] == 'r';  // "repeat"
    if (n < 1 || n > 9) {
        c.printf("usage: sled.blink <1..9> [repeat]\n");
        return hwtest::Result::Fail;
    }
    blink_code(static_cast<uint8_t>(n), rep);
    if (rep) {
        c.printf("blink code %ld running until changed (sled.set 0 stops it)\n", n);
        c.printf("ask: does the red LED flash %ld times, pause, and repeat?\n", n);
        return hwtest::Result::Info;
    }
    c.printf("blink code %ld, once\n", n);
    // Wait for it to finish so the question follows the blinks. At most 9 * 400 ms + 1 s.
    for (int i = 0; i < 100 && busy(); ++i) vTaskDelay(pdMS_TO_TICKS(kTickMs));
    c.printf("ask: did the red LED flash %ld times?\n", n);
    return hwtest::Result::Info;
}

}  // namespace

esp_err_t init() {
    if (g_ready.load()) return ESP_OK;
    gpio_config_t io = {};
    io.pin_bit_mask = 1ULL << NERF_PIN_STATUS_LED;
    io.mode = GPIO_MODE_OUTPUT;
    io.pull_up_en = GPIO_PULLUP_DISABLE;
    io.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io.intr_type = GPIO_INTR_DISABLE;
    gpio_set_level(pins::STATUS_LED, 0);
    esp_err_t err = gpio_config(&io);
    if (err != ESP_OK) return err;
    write_level(false);

    esp_timer_create_args_t args = {};
    args.callback = on_tick;
    args.name = "status_led";
    args.dispatch_method = ESP_TIMER_TASK;
    err = esp_timer_create(&args, &g_timer);
    if (err != ESP_OK) return err;
    g_ready.store(true);

    hwtest::add({"sled.set", "<0|1>", "Status LED on or off", cmd_set, hwtest::kInteractive});
    hwtest::add({"sled.blink", "<1..9> [repeat]", "Status LED blink code, once or repeating", cmd_blink,
                 hwtest::kInteractive});
    hwtest::add_status("status_led", write_status);
    return ESP_OK;
}

void set(bool on) { apply(on ? Mode::On : Mode::Off, 0, false); }

void blink_code(uint8_t n, bool repeat) {
    if (n < 1) n = 1;
    if (n > 9) n = 9;
    apply(Mode::Code, n, repeat);
}

void pattern(Pattern p) {
    switch (p) {
        case Pattern::Off: apply(Mode::Off, 0, false); break;
        case Pattern::On: apply(Mode::On, 0, false); break;
        case Pattern::Slow: apply(Mode::Slow, 0, true); break;
        case Pattern::Fast: apply(Mode::Fast, 0, true); break;
    }
}

bool busy() {
    portENTER_CRITICAL(&g_lock);
    bool b = g_state.mode == Mode::Code && !g_state.repeat;
    portEXIT_CRITICAL(&g_lock);
    return b;
}

}  // namespace status_led

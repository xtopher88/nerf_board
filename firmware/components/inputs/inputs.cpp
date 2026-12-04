// Buttons: a 2 ms sampling task on core 1, per-button debounce and a small event state machine.
#include "inputs/inputs.h"

#include <atomic>
#include <cstring>

#include "board/board.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nerf_core/hwtest.h"
#include "nerf_core/json.h"

namespace inputs {
namespace {

const char* TAG = "inputs";

constexpr uint32_t kPollMs = 2;
constexpr int kMaxListeners = 8;
constexpr int kTaskCore = 1;  // firmware-plan.md section 3: input sampling on core 1
constexpr UBaseType_t kTaskPriority = 8;
constexpr uint32_t kTaskStack = 3072;
constexpr int kLogQueueLen = 32;

struct Btn {
    gpio_num_t pin;
    int active_level;
    // Sampling task only:
    bool candidate = false;      // last raw level seen, as "active"
    uint32_t candidate_since = 0;
    bool down = false;           // debounced
    bool down_at_start = false;  // already down at init: no Press, no Click
    uint32_t down_at = 0;
    bool held = false;
    uint32_t next_repeat = 0;
    uint16_t repeats = 0;
    bool click_pending = false;
    uint32_t released_at = 0;
    bool second = false;  // this press is the second of a possible double
    // Shared:
    std::atomic<bool> pressed{false};
    std::atomic<uint32_t> counts[kEventTypeCount] = {};
};

Btn g_btn[kButtonCount] = {
    {pins::TRIG_SENSE, NERF_TRIG_PRESSED_LEVEL},
    {pins::MODE, NERF_MODE_PRESSED_LEVEL},
    {pins::BOOT, NERF_BOOT_PRESSED_LEVEL},
};

portMUX_TYPE g_lock = portMUX_INITIALIZER_UNLOCKED;
Timing g_timing;
std::atomic<Listener> g_listeners[kMaxListeners] = {};
std::atomic<int> g_listener_count{0};
std::atomic<bool> g_ready{false};

// Test commands: events are copied to this queue while a command is watching.
QueueHandle_t g_log_queue = nullptr;
std::atomic<bool> g_log_on{false};

uint32_t now_ms() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }

bool read_active(const Btn& b) { return gpio_get_level(b.pin) == b.active_level; }

void emit(Button button, EventType type, uint32_t t, uint32_t held_ms = 0, uint16_t repeat = 0) {
    Btn& b = g_btn[static_cast<int>(button)];
    b.counts[static_cast<int>(type)].fetch_add(1, std::memory_order_relaxed);
    Event e{button, type, repeat, held_ms, t};
    int n = g_listener_count.load(std::memory_order_acquire);
    for (int i = 0; i < n; ++i) {
        Listener fn = g_listeners[i].load(std::memory_order_relaxed);
        if (fn) fn(e);
    }
    if (g_log_on.load(std::memory_order_relaxed)) xQueueSend(g_log_queue, &e, 0);
}

void step(Button id, uint32_t t, const Timing& tm) {
    Btn& b = g_btn[static_cast<int>(id)];
    bool raw = read_active(b);
    if (raw != b.candidate) {
        b.candidate = raw;
        b.candidate_since = t;
    }
    bool stable = (t - b.candidate_since) >= tm.debounce_ms;

    if (stable && b.candidate != b.down) {
        b.down = b.candidate;
        b.pressed.store(b.down, std::memory_order_relaxed);
        if (b.down) {
            b.down_at = t;
            b.held = false;
            b.repeats = 0;
            b.second = b.click_pending;  // pressed again inside the double-click window
            b.click_pending = false;
            emit(id, EventType::Press, t);
        } else {
            uint32_t held_ms = t - b.down_at;
            emit(id, EventType::Release, t, held_ms);
            if (b.held || b.down_at_start) {
                b.second = false;
            } else if (b.second) {
                b.second = false;
                emit(id, EventType::Double, t, held_ms);
            } else {
                b.click_pending = true;
                b.released_at = t;
            }
            b.down_at_start = false;
        }
    }

    if (b.down && !b.down_at_start) {
        uint32_t held_ms = t - b.down_at;
        if (!b.held && held_ms >= tm.hold_ms) {
            b.held = true;
            b.second = false;
            b.next_repeat = t + tm.repeat_ms;
            emit(id, EventType::Hold, t, held_ms);
        } else if (b.held && static_cast<int32_t>(t - b.next_repeat) >= 0) {
            b.next_repeat += tm.repeat_ms;
            emit(id, EventType::Repeat, t, held_ms, ++b.repeats);
        }
    }

    if (b.click_pending && (t - b.released_at) >= tm.double_ms) {
        b.click_pending = false;
        emit(id, EventType::Click, t);
    }
}

void task(void*) {
    TickType_t last = xTaskGetTickCount();
    const TickType_t period = pdMS_TO_TICKS(kPollMs) ? pdMS_TO_TICKS(kPollMs) : 1;
    for (;;) {
        vTaskDelayUntil(&last, period);
        Timing tm = timing();
        uint32_t t = now_ms();
        for (int i = 0; i < kButtonCount; ++i) step(static_cast<Button>(i), t, tm);
    }
}

Button parse_button(const char* s, bool* ok) {
    *ok = true;
    if (s) {
        for (int i = 0; i < kButtonCount; ++i)
            if (strcmp(s, name(static_cast<Button>(i))) == 0) return static_cast<Button>(i);
    }
    *ok = false;
    return Button::Trigger;
}

void print_event(hwtest::Context& c, const Event& e) {
    c.printf("  %8lu ms  %-7s %-7s", (unsigned long)e.time_ms, name(e.button), name(e.type));
    if (e.type == EventType::Repeat) c.printf(" #%u", e.repeat);
    if (e.held_ms) c.printf(" (down %lu ms)", (unsigned long)e.held_ms);
    c.printf("\n");
}

void write_status(hwtest::JsonWriter& w) {
    w.begin_object();
    for (int i = 0; i < kButtonCount; ++i) {
        const Btn& b = g_btn[i];
        w.key(name(static_cast<Button>(i))).begin_object();
        w.kv("pressed", b.pressed.load(std::memory_order_relaxed));
        for (int k = 0; k < kEventTypeCount; ++k)
            w.kv(name(static_cast<EventType>(k)),
                 static_cast<unsigned long>(b.counts[k].load(std::memory_order_relaxed)));
        w.end_object();
    }
    Timing tm = timing();
    w.key("timing")
        .begin_object()
        .kv("debounce_ms", static_cast<int>(tm.debounce_ms))
        .kv("double_ms", static_cast<int>(tm.double_ms))
        .kv("hold_ms", static_cast<int>(tm.hold_ms))
        .kv("repeat_ms", static_cast<int>(tm.repeat_ms))
        .end_object();
    w.end_object();
}

hwtest::Result cmd_state(hwtest::Context& c) {
    if (!g_ready.load()) {
        c.printf("inputs not started\n");
        return hwtest::Result::Fail;
    }
    c.printf("button   GPIO  level  pressed  press release click double hold repeat\n");
    for (int i = 0; i < kButtonCount; ++i) {
        const Btn& b = g_btn[i];
        auto n = [&](EventType t) { return (unsigned long)b.counts[static_cast<int>(t)].load(); };
        c.printf("%-8s %4d  %5d  %-7s  %5lu %7lu %5lu %6lu %4lu %6lu\n", name(static_cast<Button>(i)),
                 static_cast<int>(b.pin), gpio_get_level(b.pin), b.pressed.load() ? "yes" : "no", n(EventType::Press), n(EventType::Release),
                 n(EventType::Click), n(EventType::Double), n(EventType::Hold), n(EventType::Repeat));
    }
    c.printf("pressed reads %s; pull-ups: %s\n", "low (all three)",
             NERF_IS_DEVKIT ? "internal (dev kit)" : "on the board (BOOT also internal)");
    return hwtest::Result::Info;
}

hwtest::Result cmd_wait(hwtest::Context& c) {
    bool ok;
    Button want = parse_button(c.arg(1), &ok);
    long timeout_s = c.arg_int(2, 15);
    if (!ok || timeout_s < 1 || timeout_s > 120) {
        c.printf("usage: in.wait <trigger|mode|boot> [timeout_s 1..120]\n");
        return hwtest::Result::Fail;
    }
    if (!g_ready.load()) {
        c.printf("inputs not started\n");
        return hwtest::Result::Fail;
    }
    xQueueReset(g_log_queue);
    g_log_on.store(true);
    c.printf("press and release %s now (waiting %ld s)\n", name(want), timeout_s);

    hwtest::Result r = hwtest::Result::Fail;
    bool seen_press = false;
    TickType_t end = xTaskGetTickCount() + pdMS_TO_TICKS(timeout_s * 1000);
    Event e;
    while (static_cast<int32_t>(end - xTaskGetTickCount()) > 0) {
        if (xQueueReceive(g_log_queue, &e, pdMS_TO_TICKS(100)) != pdTRUE) continue;
        if (e.button != want) continue;
        print_event(c, e);
        if (e.type == EventType::Press) {
            seen_press = true;
            r = hwtest::Result::Pass;
            // Give the release a moment so its duration is shown, then stop.
            end = xTaskGetTickCount() + pdMS_TO_TICKS(3000);
        } else if (e.type == EventType::Release && seen_press) {
            break;
        }
    }
    g_log_on.store(false);
    c.printf(seen_press ? "%s press seen\n" : "no %s press within the time\n", name(want));
    return r;
}

hwtest::Result cmd_log(hwtest::Context& c) {
    long secs = c.arg_int(1, 10);
    if (secs < 1 || secs > 300) {
        c.printf("usage: in.log [seconds 1..300]\n");
        return hwtest::Result::Fail;
    }
    if (!g_ready.load()) {
        c.printf("inputs not started\n");
        return hwtest::Result::Fail;
    }
    xQueueReset(g_log_queue);
    g_log_on.store(true);
    c.printf("logging button events for %ld s: press, click, double-click and hold the buttons\n", secs);
    int n = 0;
    TickType_t end = xTaskGetTickCount() + pdMS_TO_TICKS(secs * 1000);
    Event e;
    while (static_cast<int32_t>(end - xTaskGetTickCount()) > 0) {
        if (xQueueReceive(g_log_queue, &e, pdMS_TO_TICKS(100)) == pdTRUE) {
            print_event(c, e);
            ++n;
        }
    }
    g_log_on.store(false);
    c.printf("%d events\n", n);
    return hwtest::Result::Info;
}

}  // namespace

esp_err_t init() {
    if (g_ready.load()) return ESP_OK;
    for (auto& b : g_btn) {
        gpio_config_t io = {};
        io.pin_bit_mask = 1ULL << b.pin;
        io.mode = GPIO_MODE_INPUT;
        // The dev kit has no external pull-ups on TRIG_SENSE and MODE. BOOT gets the internal one everywhere: it
        // is a strapping pin with its own pull-up, and the internal one only adds to it.
        bool internal = NERF_IS_DEVKIT || b.pin == pins::BOOT;
        io.pull_up_en = internal ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE;
        io.pull_down_en = GPIO_PULLDOWN_DISABLE;
        io.intr_type = GPIO_INTR_DISABLE;
        esp_err_t err = gpio_config(&io);
        if (err != ESP_OK) return err;
    }
    // Let a pull-up charge a floating input before the first reading.
    vTaskDelay(pdMS_TO_TICKS(2));
    uint32_t t = now_ms();
    for (auto& b : g_btn) {
        b.candidate = read_active(b);
        b.candidate_since = t;
        b.down = b.candidate;
        b.down_at = t;
        b.down_at_start = b.down;  // e.g. the trigger held to turn the board on: no Press for it
        b.pressed.store(b.down);
    }

    g_log_queue = xQueueCreate(kLogQueueLen, sizeof(Event));
    if (!g_log_queue) return ESP_ERR_NO_MEM;
    if (xTaskCreatePinnedToCore(task, "inputs", kTaskStack, nullptr, kTaskPriority, nullptr, kTaskCore) != pdPASS)
        return ESP_ERR_NO_MEM;
    g_ready.store(true);

    hwtest::add({"in.state", "", "Buttons now: level, pressed, event counts", cmd_state, hwtest::kAuto});
    hwtest::add({"in.wait", "<trigger|mode|boot> [timeout_s]", "Press the button: passes when the press is seen",
                 cmd_wait, hwtest::kInteractive});
    hwtest::add({"in.log", "[seconds]", "Print button events as they happen", cmd_log, hwtest::kInteractive});
    hwtest::add_status("inputs", write_status);
    ESP_LOGI(TAG, "trigger GPIO%d, mode GPIO%d, boot GPIO%d; down at start: %s%s%s", NERF_PIN_TRIG_SENSE,
             NERF_PIN_MODE, NERF_PIN_BOOT, g_btn[0].down ? "trigger " : "", g_btn[1].down ? "mode " : "",
             g_btn[2].down ? "boot" : "");
    return ESP_OK;
}

bool add_listener(Listener fn) {
    if (!fn) return false;
    bool ok = false;
    portENTER_CRITICAL(&g_lock);
    int n = g_listener_count.load(std::memory_order_relaxed);
    if (n < kMaxListeners) {
        g_listeners[n].store(fn, std::memory_order_relaxed);
        g_listener_count.store(n + 1, std::memory_order_release);
        ok = true;
    }
    portEXIT_CRITICAL(&g_lock);
    if (!ok) ESP_LOGE(TAG, "listener table full");
    return ok;
}

bool pressed(Button b) { return g_btn[static_cast<int>(b)].pressed.load(std::memory_order_relaxed); }

void set_timing(const Timing& t) {
    auto clamp = [](uint16_t v, uint16_t lo, uint16_t hi) { return v < lo ? lo : (v > hi ? hi : v); };
    Timing c;
    c.debounce_ms = clamp(t.debounce_ms, 4, 50);
    c.double_ms = clamp(t.double_ms, 100, 1000);
    c.hold_ms = clamp(t.hold_ms, 200, 5000);
    c.repeat_ms = clamp(t.repeat_ms, 50, 2000);
    portENTER_CRITICAL(&g_lock);
    g_timing = c;
    portEXIT_CRITICAL(&g_lock);
}

Timing timing() {
    portENTER_CRITICAL(&g_lock);
    Timing t = g_timing;
    portEXIT_CRITICAL(&g_lock);
    return t;
}

const char* name(Button b) {
    switch (b) {
        case Button::Trigger: return "trigger";
        case Button::Mode: return "mode";
        case Button::Boot: return "boot";
    }
    return "?";
}

const char* name(EventType t) {
    switch (t) {
        case EventType::Press: return "press";
        case EventType::Release: return "release";
        case EventType::Click: return "click";
        case EventType::Double: return "double";
        case EventType::Hold: return "hold";
        case EventType::Repeat: return "repeat";
    }
    return "?";
}

}  // namespace inputs

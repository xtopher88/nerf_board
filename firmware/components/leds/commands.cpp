// led.* hardware test commands and the "leds" status. Uses only the public API (leds.h), so it is thread-safe.
#include <cstdlib>
#include <cstring>

#include "board/board.h"
#include "effects.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "leds/leds.h"
#include "leds_internal.h"
#include "nerf_core/hwtest.h"
#include "nerf_core/json.h"

namespace leds {
namespace {

using hwtest::Context;
using hwtest::Result;

constexpr uint8_t kTestLevel = 32;  // led.test colours: low, so the test stays well under the USB ceiling

// Reads argument i as an integer in [lo, hi]. Prints why and returns false if it is missing or out of range.
bool arg_in(Context& c, int i, long lo, long hi, long* out, const char* what) {
    const char* s = c.arg(i);
    char* end = nullptr;
    long v = s ? strtol(s, &end, 0) : 0;
    if (!s || end == s || *end != '\0' || v < lo || v > hi) {
        c.printf("%s: give a number from %ld to %ld\n", what, lo, hi);
        return false;
    }
    *out = v;
    return true;
}

// Optional colour at arguments i..i+2 (and W at i+3). def if absent.
bool arg_color(Context& c, int i, Rgbw def, Rgbw* out) {
    if (c.nargs() < i) {
        *out = def;
        return true;
    }
    long r, g, b, w = 0;
    if (!arg_in(c, i, 0, 255, &r, "r") || !arg_in(c, i + 1, 0, 255, &g, "g") || !arg_in(c, i + 2, 0, 255, &b, "b"))
        return false;
    if (c.nargs() >= i + 3 && !arg_in(c, i + 3, 0, 255, &w, "w")) return false;
    *out = {static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b), static_cast<uint8_t>(w)};
    return true;
}

Result fail_err(Context& c, esp_err_t err) {
    c.printf("failed: %s\n", esp_err_to_name(err));
    return Result::Fail;
}

void print_state(Context& c) {
    Status s = status();
    c.printf("%s x%u (%s)", type_info(s.type).name, s.count, s.order);
    if (s.count2) c.printf(" + chain 2 on LED_CLK: %s x%u (%s)", type_info(s.type2).name, s.count2, s.order2);
    if (type_info(s.type).clocked)
        c.printf(", clock %u Hz (set %u Hz)", static_cast<unsigned>(s.clock_hz), static_cast<unsigned>(s.clock_real_hz));
    c.printf(", %s%s, effect %s\n", s.powered ? "on" : "off", s.held_on ? " (held)" : "", effect_name(s.effect));
}

Result cmd_on(Context& c) {
    esp_err_t err = hold_on();
    if (err != ESP_OK) return fail_err(c, err);
    Status s = status();
    c.printf("LED 5 V on and held (until led.off). Idle estimate %u mA for %u LEDs\n",
             static_cast<unsigned>((static_cast<uint32_t>(s.count + s.count2) * s.idle_ua_per_led + 500) / 1000),
             static_cast<unsigned>(s.count + s.count2));
    return Result::Info;
}

Result cmd_off(Context& c) {
    off();
    c.printf("LEDs off: black sent, clock and data held low, LED_EN low\n");
    return Result::Info;
}

Result cmd_fill(Context& c) {
    if (c.nargs() < 3) {
        c.printf("usage: led.fill <r> <g> <b> [w]\n");
        return Result::Fail;
    }
    Rgbw col;
    if (!arg_color(c, 1, {}, &col)) return Result::Fail;
    fill(col);
    c.printf("filled %u LEDs with %u %u %u %u\n", count(), col.r, col.g, col.b, col.w);
    return Result::Info;
}

Result cmd_set(Context& c) {
    uint16_t n = count();
    long i;
    if (c.nargs() < 4 || n == 0) {
        c.printf("usage: led.set <i> <r> <g> <b> [w]  (i from 0 to %d)\n", n ? n - 1 : 0);
        return Result::Fail;
    }
    Rgbw col;
    if (!arg_in(c, 1, 0, n - 1, &i, "i") || !arg_color(c, 2, {}, &col)) return Result::Fail;
    set_pixel(static_cast<uint16_t>(i), col);
    c.printf("LED %ld = %u %u %u %u\n", i, col.r, col.g, col.b, col.w);
    return Result::Info;
}

Result cmd_bright(Context& c) {
    long b, f;
    if (c.nargs() < 1 || !arg_in(c, 1, 0, 255, &b, "brightness")) return Result::Fail;
    set_brightness(static_cast<uint8_t>(b));
    if (c.nargs() >= 2) {
        if (!arg_in(c, 2, 0, 31, &f, "brightness field")) return Result::Fail;
        set_hw_brightness(static_cast<uint8_t>(f));
    }
    Status s = status();
    c.printf("brightness %u/255, brightness field %u/31 (clocked types)\n", s.brightness, s.hw_brightness);
    return Result::Info;
}

void wait_ms(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

Result cmd_test(Context& c) {
    long step = 200;
    if (c.nargs() >= 1 && !arg_in(c, 1, 20, 5000, &step, "step_ms")) return Result::Fail;
    Status s = status();
    uint16_t n = static_cast<uint16_t>(s.count + s.count2);
    if (n == 0) {
        c.printf("no LEDs configured (led.type)\n");
        return Result::Skip;
    }
    print_state(c);
    const struct {
        const char* name;
        Rgbw col;
    } kSteps[] = {
        {"red", {kTestLevel, 0, 0, 0}},
        {"green", {0, kTestLevel, 0, 0}},
        {"blue", {0, 0, kTestLevel, 0}},
        {"white", {kTestLevel, kTestLevel, kTestLevel, 0}},
    };
    for (const auto& st : kSteps) {
        c.printf("all %s\n", st.name);
        fill(st.col);
        wait_ms(1000);
    }
    c.printf("one at a time, white, %ld ms each\n", step);
    static Rgbw px[kMaxPerChain * 2];  // commands run one at a time (hwtest lock), so static is safe
    for (uint16_t i = 0; i < n; ++i) {
        memset(px, 0, sizeof px);
        px[i] = {kTestLevel, kTestLevel, kTestLevel, 0};
        set_pixels(0, px, n);
        wait_ms(static_cast<uint32_t>(step));
    }
    clear();
    if (s.count2)
        c.printf("ask: did all %u LEDs light red, then green, then blue, then white, and then one at a time from the "
                 "connector end (first the %u on LED_DATA, then the %u on LED_CLK), with none missing or extra?\n",
                 n, s.count, s.count2);
    else
        c.printf("ask: did all %u LEDs light red, then green, then blue, then white, and then one at a time from the "
                 "connector end to the last, with none missing or extra?\n",
                 n);
    return Result::Info;
}

Result cmd_rainbow(Context& c) {
    float s = c.arg_float(1, 5.0f);
    if (s < 0.1f || s > 600.0f) {
        c.printf("period: 0.1 to 600 s\n");
        return Result::Fail;
    }
    effect_rainbow(static_cast<uint32_t>(s * 1000.0f));
    c.printf("rainbow, one turn every %.1f s\n", static_cast<double>(s));
    return Result::Info;
}

Result cmd_chase(Context& c) {
    Rgbw col;
    if (!arg_color(c, 1, {0, 0, 128, 0}, &col)) return Result::Fail;
    float s = c.nargs() >= 4 ? c.arg_float(4, 2.0f) : 2.0f;
    if (s < 0.05f || s > 600.0f) {
        c.printf("lap: 0.05 to 600 s\n");
        return Result::Fail;
    }
    effect_chase(col, static_cast<uint32_t>(s * 1000.0f));
    c.printf("chase %u %u %u, one lap every %.2f s\n", col.r, col.g, col.b, static_cast<double>(s));
    return Result::Info;
}

Result cmd_bar(Context& c) {
    long pct;
    if (c.nargs() < 1 || !arg_in(c, 1, 0, 100, &pct, "percent")) return Result::Fail;
    Rgbw col;
    if (!arg_color(c, 2, {0, 128, 0, 0}, &col)) return Result::Fail;
    effect_bar(static_cast<uint16_t>(pct * 10), col);
    c.printf("bar at %ld%%\n", pct);
    return Result::Info;
}

Result cmd_type(Context& c) {
    Type t;
    if (c.nargs() < 1 || !parse_type(c.arg(1), &t)) {
        c.printf("usage: led.type <3-wire|4-wire|apa102|sk9822|hd107s|ws2812b|ws2813|ws2811|sk6812|sk6812w|custom> [count] [order]\n");
        return Result::Fail;
    }
    long n = status().count;
    if (c.nargs() >= 2 && !arg_in(c, 2, 0, kMaxPerChain, &n, "count")) return Result::Fail;
    esp_err_t err = set_chain(0, t, static_cast<uint16_t>(n), c.arg(3));
    if (err != ESP_OK) {
        c.printf("refused (order must use R, G, B once each, plus W for RGBW types)\n");
        return fail_err(c, err);
    }
    print_state(c);
    return Result::Info;
}

Result cmd_chain2(Context& c) {
    if (c.nargs() < 1) {
        c.printf("usage: led.chain2 <none|one-wire type> [count] [order]\n");
        return Result::Fail;
    }
    if (strcmp(c.arg(1), "none") == 0) {
        esp_err_t err = set_chain(1, Type::WS2812B, 0);
        if (err != ESP_OK) return fail_err(c, err);
        print_state(c);
        return Result::Info;
    }
    Type t;
    if (!parse_type(c.arg(1), &t) || type_info(t).clocked) {
        c.printf("chain 2 takes a one-wire type (3-wire, ws2812b, ws2813, ws2811, sk6812, sk6812w, custom)\n");
        return Result::Fail;
    }
    long n = 1;
    if (c.nargs() >= 2 && !arg_in(c, 2, 0, kMaxPerChain, &n, "count")) return Result::Fail;
    esp_err_t err = set_chain(1, t, static_cast<uint16_t>(n), c.arg(3));
    if (err == ESP_ERR_INVALID_STATE) {
        c.printf("chain 2 needs a one-wire type on chain 1: a clocked type uses both wires\n");
        return Result::Fail;
    }
    if (err != ESP_OK) return fail_err(c, err);
    print_state(c);
    return Result::Info;
}

Result cmd_clock(Context& c) {
    long hz;
    if (c.nargs() < 1 || !arg_in(c, 1, 100000, 20000000, &hz, "clock_hz")) return Result::Fail;
    esp_err_t err = set_clock_hz(static_cast<uint32_t>(hz));
    if (err != ESP_OK) return fail_err(c, err);
    c.printf("SPI clock %ld Hz from the next frame (the driver reports the real rate in status once on)\n", hz);
    return Result::Info;
}

Result cmd_ma(Context& c) {
    Status s = status();
    print_state(c);
    c.printf("estimate %u mA sent (%u mA wanted before the limit), limit scale %u.%u%%\n",
             static_cast<unsigned>(s.est_ma), static_cast<unsigned>(s.want_ma), s.limit_permille / 10,
             s.limit_permille % 10);
    c.printf("ceiling %u mA: board %u mA (%s), configured %u mA\n", static_cast<unsigned>(s.ceiling_ma),
             static_cast<unsigned>(s.usb_present ? NERF_LED_MAX_MA_USB : NERF_LED_MAX_MA_BATTERY),
             s.usb_present ? "USB present" : "battery", static_cast<unsigned>(s.config_max_ma));
    c.printf("model: %u mA a channel at 255, %u uA idle a LED, brightness %u/255, field %u/31\n", s.ma_per_channel,
             s.idle_ua_per_led, s.brightness, s.hw_brightness);
    return Result::Info;
}

Result cmd_max(Context& c) {
    long ma;
    if (c.nargs() < 1 || !arg_in(c, 1, 0, 100000, &ma, "max_ma")) return Result::Fail;
    set_max_ma(static_cast<uint32_t>(ma));
    Status s = status();
    c.printf("configured %u mA; ceiling in force %u mA (never above the board's %u mA on battery, %u mA on USB)\n",
             static_cast<unsigned>(s.config_max_ma), static_cast<unsigned>(s.ceiling_ma), NERF_LED_MAX_MA_BATTERY,
             NERF_LED_MAX_MA_USB);
    return Result::Info;
}

Result cmd_model(Context& c) {
    long ma, idle;
    Status s = status();
    if (c.nargs() < 1 || !arg_in(c, 1, 1, 200, &ma, "ma_per_channel")) return Result::Fail;
    idle = s.idle_ua_per_led;
    if (c.nargs() >= 2 && !arg_in(c, 2, 0, 10000, &idle, "idle_ua")) return Result::Fail;
    set_current_model(static_cast<uint16_t>(ma), static_cast<uint16_t>(idle));
    c.printf("estimate uses %ld mA a channel, %ld uA idle a LED\n", ma, idle);
    return Result::Info;
}

void log_to_ctx(void* ctx, const char* line) { static_cast<Context*>(ctx)->printf("%s\n", line); }

Result cmd_selfcheck(Context& c) {
    int fails = self_test(log_to_ctx, &c) + fx::self_test(log_to_ctx, &c);
    c.printf("%d failed\n", fails);
    return fails ? Result::Fail : Result::Pass;
}

void status_json(hwtest::JsonWriter& w) {
    Status s = status();
    w.begin_object()
        .kv("type", type_info(s.type).name)
        .kv("count", static_cast<unsigned>(s.count))
        .kv("order", s.order);
    w.key("chain2");
    if (s.count2)
        w.begin_object()
            .kv("type", type_info(s.type2).name)
            .kv("count", static_cast<unsigned>(s.count2))
            .kv("order", s.order2)
            .end_object();
    else
        w.null();
    w.kv("clock_hz", static_cast<unsigned>(s.clock_hz))
        .kv("clock_real_hz", static_cast<unsigned>(s.clock_real_hz))
        .kv("powered", s.powered)
        .kv("held_on", s.held_on)
        .kv("paused", s.paused)
        .kv("brightness", static_cast<unsigned>(s.brightness))
        .kv("est_ma", static_cast<unsigned>(s.est_ma))
        .kv("want_ma", static_cast<unsigned>(s.want_ma))
        .kv("ceiling_ma", static_cast<unsigned>(s.ceiling_ma))
        .kv("usb", s.usb_present)
        .kv("limit", s.limit_permille / 1000.0, 3)
        .kv("effect", effect_name(s.effect))
        .kv("frames", static_cast<unsigned>(s.frames))
        .kv("errors", static_cast<unsigned>(s.errors))
        .end_object();
}

}  // namespace

void register_commands() {
    using hwtest::add;
    add({"led.on", "", "Turn the LED 5 V on and hold it on, even while black", cmd_on, hwtest::kNone});
    add({"led.off", "", "Black, clock and data low, then LED_EN low; stops effects", cmd_off, hwtest::kNone});
    add({"led.fill", "<r> <g> <b> [w]", "Set every LED to one colour", cmd_fill, hwtest::kNone});
    add({"led.set", "<i> <r> <g> <b> [w]", "Set one LED", cmd_set, hwtest::kNone});
    add({"led.bright", "<0-255> [field 0-31]", "Global brightness, and the clocked types' brightness field",
         cmd_bright, hwtest::kNone});
    add({"led.test", "[step_ms]", "Red, green, blue, white, then each LED in turn: check order and count", cmd_test,
         hwtest::kInteractive});
    add({"led.rainbow", "[period_s]", "Rainbow effect", cmd_rainbow, hwtest::kNone});
    add({"led.chase", "[r g b] [lap_s]", "Chase effect", cmd_chase, hwtest::kNone});
    add({"led.bar", "<percent> [r g b]", "Bar effect showing a value", cmd_bar, hwtest::kNone});
    add({"led.type", "<type> [count] [order]", "LED type, count and colour order (chain 1)", cmd_type,
         hwtest::kNone});
    add({"led.chain2", "<none|type> [count] [order]", "Second one-wire chain on LED_CLK", cmd_chain2, hwtest::kNone});
    add({"led.clock", "<hz>", "SPI clock for clocked types", cmd_clock, hwtest::kNone});
    add({"led.ma", "", "Current estimate for this frame, and the ceiling", cmd_ma, hwtest::kNone});
    add({"led.max", "<ma>", "Configured current ceiling (cannot exceed the board's)", cmd_max, hwtest::kNone});
    add({"led.model", "<ma_per_channel> [idle_ua]", "Currents used by the estimate", cmd_model, hwtest::kNone});
    add({"led.selfcheck", "", "Encoders, current limit and effects on known frames (no hardware)", cmd_selfcheck,
         hwtest::kAuto});
    hwtest::add_status("leds", status_json);
}

}  // namespace leds

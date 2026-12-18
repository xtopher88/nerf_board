// LED layers (engine/lights.h), the button state machine (engine/buttons.h), and the LED driver's portable core.
#include "check.h"
#include "effects.h"
#include "engine/buttons.h"
#include "engine/lights.h"
#include "engine/profile.h"
#include "leds/core.h"
#include "wav.h"

using namespace engine;

namespace {

LightAction light(Fx fx, const char* color, const char* leds, uint32_t ms = 0) {
    LightAction a;
    a.fx = fx;
    a.top = fx_info(fx).top;
    parse_color(color, a.color);
    a.leds = leds;
    a.ms = ms ? ms : fx_info(fx).ms;
    a.period_ms = fx_info(fx).period_ms;
    return a;
}

BoardConfig board10() {
    BoardConfig b;
    b.led_count = 10;
    b.groups = {{"muzzle", "0-2"}, {"bar", "3-9"}};
    return b;
}

}  // namespace

TEST(lights_base_replaces_top_stacks) {
    Lights L;
    L.configure(board10());
    uint8_t px[30];
    L.apply(light(Fx::Solid, "#ff0000", ""), 0, 1);
    L.apply(light(Fx::Solid, "#0000ff", "muzzle"), 0, 1);
    L.render(10, nullptr, 1, px);
    CHECK_EQ(px[0], 0);
    CHECK_EQ(px[2], 255);   // LED 0 blue
    CHECK_EQ(px[9], 255);   // LED 3 red
    CHECK_EQ(L.active(), static_cast<size_t>(2));
    // A top flash on the bar: brighter channel wins, then it ends.
    L.apply(light(Fx::Flash, "#00ff00", "bar", 60), 100, 1);
    L.render(120, nullptr, 1, px);
    CHECK_EQ(px[9], 255);
    CHECK_EQ(px[10], 255);
    L.render(170, nullptr, 1, px);
    CHECK_EQ(px[10], 0);
    // "off" clears the base under it.
    L.apply(light(Fx::Off, "#000000", "0-1"), 200, 1);
    L.render(210, nullptr, 1, px);
    CHECK_EQ(px[2], 0);
    CHECK_EQ(px[8], 255);  // LED 2 still blue
}

TEST(lights_effect_shapes) {
    Lights L;
    L.configure(board10());
    uint8_t px[30];
    // Muzzle: white at first, the colour at a quarter, dark at the end.
    L.apply(light(Fx::Muzzle, "#ff6000", "muzzle", 200), 0, 1);
    L.render(0, nullptr, 1, px);
    CHECK_EQ(px[1], 255);
    L.render(50, nullptr, 1, px);
    CHECK_EQ(px[0], 255);
    CHECK_EQ(px[1], 96);
    CHECK_EQ(px[2], 0);
    L.render(199, nullptr, 1, px);
    CHECK(px[0] < 5);
    // Bar: 7 LEDs at 50 % of its variable: 3.5 lit.
    L.clear();
    LightAction bar = light(Fx::Bar, "#00ff00", "bar");
    bar.value = 0;
    L.apply(bar, 0, 1);
    const float half[1] = {0.5f};
    L.render(0, half, 1, px);
    CHECK_EQ(px[3 * 3 + 1], 255);
    CHECK_EQ(px[3 * 6 + 1], 134);  // half-lit: 5 % of the colour plus half the rest
    CHECK_EQ(px[3 * 9 + 1], 13);   // 5 % of the colour
    // Sweep fills along the LEDs.
    L.clear();
    L.apply(light(Fx::Sweep, "#ffffff", "", 1000), 0, 1);
    L.render(500, nullptr, 1, px);
    CHECK_EQ(px[0], 255);
    CHECK_EQ(px[27], 0);
}

TEST(buttons_click_double_hold) {
    ButtonFsm b;
    Timing tm;
    b.set_timing(tm);
    std::vector<std::string> ev;
    auto emit = [&](ButtonEvent e, int64_t t, uint32_t held, uint16_t rep) {
        ev.push_back(std::to_string(t) + " " + name(e) + (held ? " " + std::to_string(held) : "") +
                     (rep ? " #" + std::to_string(rep) : ""));
    };
    // Click: press, release, then click after the double window.
    b.set(true, 0, emit);
    b.set(false, 100, emit);
    b.tick(399, emit);
    CHECK_EQ(ev.size(), static_cast<size_t>(2));
    b.tick(400, emit);
    CHECK_EQ(ev.back(), std::string("400 click 100"));
    // Double: no click.
    ev.clear();
    b.set(true, 1000, emit);
    b.set(false, 1080, emit);
    b.set(true, 1200, emit);
    b.set(false, 1260, emit);
    b.tick(3000, emit);
    CHECK_EQ(ev.size(), static_cast<size_t>(5));
    CHECK_EQ(ev[4], std::string("1260 double 60"));
    // Hold and repeat, released: no click. Timed events come at their exact times.
    ev.clear();
    b.set(true, 5000, emit);
    b.tick(6337, emit);
    CHECK_EQ(ev[1], std::string("5800 hold 800"));
    CHECK_EQ(ev[2], std::string("6050 repeat 1050 #1"));
    CHECK_EQ(ev[3], std::string("6300 repeat 1300 #2"));
    b.set(false, 6400, emit);
    b.tick(9000, emit);
    CHECK_EQ(ev.back(), std::string("6400 release 1400"));
    CHECK_EQ(b.next_due(), -1);
}

TEST(led_driver_core_self_tests) {
    int lines = 0;
    auto log = [](void* ctx, const char* line) {
        ++*static_cast<int*>(ctx);
        if (line[0] == 'F') std::printf("    %s\n", line);
    };
    CHECK_EQ(leds::self_test(log, &lines), 0);
    CHECK_EQ(leds::fx::self_test(log, &lines), 0);
    CHECK(lines > 0);
}

// config.json's LED type (engine) and the driver's must read every name as the same chip.
TEST(led_type_names_match_the_driver) {
    for (const char* name : {"apa102", "APA102C", "sk9822", "hd107s", "ws2812b", "WS2812", "ws2813", "ws2811",
                             "sk6812", "sk6812_rgbw", "sk6812w", "3-wire", "3 wire", "3wire", "3_Wire", "4-wire",
                             "4WIRE"}) {
        const std::string canon = led_type_canonical(name);
        leds::Type t;
        CHECK(!canon.empty());
        CHECK(leds::parse_type(name, &t));
        CHECK_EQ(std::string(leds::type_info(t).name), canon);
    }
}

TEST(wav_parser) {
    // A 4-frame mono 16-bit 22050 Hz file.
    const uint8_t wav[] = {'R', 'I', 'F', 'F', 44, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0,
                           1,   0,   1,   0,   0x22, 0x56, 0, 0, 0x44, 0xAC, 0, 0, 2, 0, 16, 0,
                           'd', 'a', 't', 'a', 8,   0,   0,   0,   1,   0,   2,   0,   3,   0,   4,   0};
    audio::wav::Info info;
    CHECK(audio::wav::parse_memory(wav, sizeof wav, info) == audio::wav::Error::None);
    CHECK_EQ(info.rate, 22050u);
    CHECK_EQ(info.frames(), 4u);
    const uint8_t bad[] = {'R', 'I', 'F', 'X', 0, 0, 0, 0, 'W', 'A', 'V', 'E'};
    CHECK(audio::wav::parse_memory(bad, sizeof bad, info) != audio::wav::Error::None);
    CHECK_EQ(audio::wav::resampled_length(100, 44100, 22050), static_cast<size_t>(50));
}

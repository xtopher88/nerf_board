// The behaviour engine on the example profiles (engine/engine.h).
#include "check.h"
#include "helpers.h"

using namespace engine;

namespace {

struct Rig {
    Recorder rec;
    Engine eng{rec};
    explicit Rig(const char* profile) {
        eng.set_board(example_board());
        eng.set_profile(load_example_profile(profile));
    }
    void press(Button b, int64_t t) { eng.button(b, ButtonEvent::Press, t); }
    void release(Button b, int64_t t, uint32_t held) { eng.button(b, ButtonEvent::Release, t, held); }
    void click(Button b, int64_t t) {
        press(b, t);
        release(b, t + 80, 80);
        eng.button(b, ButtonEvent::Click, t + 380, 80);
    }
};

int fire_sounds(const Recorder& r) {
    int n = 0;
    for (const auto& s : r.sounds)
        if (s == "fire1.wav" || s == "fire2.wav" || s == "fire3.wav") ++n;
    return n;
}

}  // namespace

TEST(rifle_boot) {
    Rig r("rifle");
    r.eng.power_on(0);
    CHECK(r.eng.on());
    CHECK_EQ(r.eng.ammo(), 30);
    CHECK(r.rec.has("0 play boot.wav"));
    CHECK(r.rec.has("0 event boot [P#0]"));
    CHECK(!r.rec.has("500 play hum.wav loop ch=hum"));
    r.eng.advance(499);
    CHECK(!r.rec.has("500 play hum.wav loop ch=hum"));
    r.eng.advance(500);
    CHECK(r.rec.has("500 play hum.wav loop ch=hum"));
}

TEST(rifle_single_burst_auto) {
    Rig r("rifle");
    r.eng.power_on(0);
    r.eng.advance(1000);
    r.rec.clear();

    // Single: one shot per press.
    r.press(Button::Trigger, 1000);
    CHECK_EQ(fire_sounds(r.rec), 1);
    CHECK_EQ(r.eng.ammo(), 29);
    CHECK(r.rec.has("1000 event trigger.press [M0#0]"));
    r.release(Button::Trigger, 1050, 50);
    r.eng.advance(2000);
    CHECK_EQ(fire_sounds(r.rec), 1);

    // Mode click: Burst, and mode.enter runs after the click's own rules.
    r.click(Button::Mode, 2000);
    CHECK_EQ(r.eng.mode(), 1);
    CHECK(r.rec.has("2380 event mode.enter [P#3]"));
    CHECK(r.rec.has("2380 play mode.wav"));

    // Burst: three shots 90 ms apart.
    r.rec.clear();
    r.press(Button::Trigger, 3000);
    r.release(Button::Trigger, 3020, 20);
    r.eng.advance(4000);
    CHECK_EQ(fire_sounds(r.rec), 3);
    CHECK_EQ(r.eng.ammo(), 26);
    CHECK(r.rec.has("3180 play fire1.wav") || r.rec.has("3180 play fire2.wav"));

    // Auto: every 100 ms while held. Released at 250: shots at 0, 100 and 200.
    r.click(Button::Mode, 4000);
    CHECK_EQ(r.eng.mode(), 2);
    r.rec.clear();
    r.press(Button::Trigger, 5000);
    r.eng.advance(5249);
    r.release(Button::Trigger, 5250, 250);
    r.eng.advance(6000);
    CHECK_EQ(fire_sounds(r.rec), 3);
    CHECK_EQ(r.eng.ammo(), 23);
}

TEST(rifle_auto_stops_when_empty_and_on_mode_change) {
    Rig r("rifle");
    r.eng.power_on(0);
    r.click(Button::Mode, 100);
    r.click(Button::Mode, 600);
    CHECK_EQ(r.eng.mode(), 2);
    r.rec.clear();
    r.press(Button::Trigger, 1000);
    r.eng.advance(10000);  // held for 9 s: 30 rounds, then the condition stops the repeat
    CHECK_EQ(fire_sounds(r.rec), 30);
    CHECK_EQ(r.eng.ammo(), 0);
    CHECK_EQ(r.rec.count_prefix("event ammo.low"), 1);
    CHECK_EQ(r.rec.count_prefix("event ammo.empty"), 1);
    CHECK(r.rec.has("3300 event ammo.low [P#7]"));  // the 24th shot leaves 6
    r.release(Button::Trigger, 10000, 9000);

    // Empty: the click.
    r.rec.clear();
    r.press(Button::Trigger, 11000);
    CHECK(r.rec.has("11000 play empty.wav"));
    r.release(Button::Trigger, 11050, 50);

    // Reload with mode held: refilled after 350 ms, with ammo.full.
    r.eng.button(Button::Mode, ButtonEvent::Press, 12000);
    r.eng.button(Button::Mode, ButtonEvent::Hold, 12800, 800);
    CHECK(r.rec.has("12800 play reload.wav"));
    CHECK_EQ(r.eng.ammo(), 0);
    r.eng.advance(13150);
    CHECK_EQ(r.eng.ammo(), 30);
    CHECK(r.rec.has("13150 event ammo.full []"));
    r.release(Button::Mode, 13200, 1200);

    // A mode change stops an auto burst.
    r.rec.clear();
    r.press(Button::Trigger, 20000);
    r.eng.advance(20150);  // shots at 0 and 100
    r.click(Button::Mode, 20160);  // click at 20540: shots at 200..500 came first
    r.eng.advance(22000);
    CHECK_EQ(r.eng.mode(), 0);
    CHECK_EQ(fire_sounds(r.rec), 6);
}

TEST(rifle_idle_and_wake) {
    Rig r("rifle");
    r.eng.power_on(0);
    r.eng.advance(29999);
    CHECK(!r.eng.idle());
    r.eng.advance(31000);
    CHECK(r.eng.idle());
    CHECK(r.rec.has("30000 event idle [P#15]"));
    CHECK(r.rec.has("30000 stop hum"));
    r.rec.clear();
    r.press(Button::Trigger, 40000);
    CHECK(!r.eng.idle());
    // wake runs before the press that ended idle.
    CHECK_EQ(r.rec.lines[1], std::string("40000 event wake [P#16]"));
    CHECK(r.rec.has("40000 event trigger.press [M0#0]"));
    CHECK_EQ(r.eng.next_due(), 70000);
}

TEST(rifle_shutdown) {
    Rig r("rifle");
    r.eng.power_on(0);
    r.eng.advance(1000);
    r.rec.clear();
    r.eng.request_off(2000);
    CHECK(r.eng.stopping());
    CHECK(r.rec.has("2000 play shutdown.wav"));
    // Buttons are ignored while turning off.
    r.press(Button::Trigger, 2100);
    CHECK_EQ(fire_sounds(r.rec), 0);
    r.eng.advance(3499);
    CHECK_EQ(r.rec.offs, 0);
    r.eng.advance(3500);
    CHECK_EQ(r.rec.offs, 1);
    CHECK(r.rec.has("3500 stop all"));
    CHECK(!r.eng.on());
    uint8_t px[30];
    r.eng.render(3600, px);
    for (uint8_t b : px) CHECK_EQ(b, 0);
    // On again: the first mode and full ammo.
    r.eng.power_on(5000);
    CHECK_EQ(r.eng.mode(), 0);
    CHECK_EQ(r.eng.ammo(), 30);
}

TEST(rifle_lights) {
    Rig r("rifle");
    r.eng.power_on(0);
    r.eng.advance(600);
    uint8_t px[30];
    r.eng.render(600, px);
    // The bar (LEDs 3-9) shows full ammo in green.
    CHECK_EQ(px[3 * 9 + 1], 255);
    // Fire: the muzzle LEDs (0-2) go white-hot at once.
    r.press(Button::Trigger, 1000);
    r.eng.render(1000, px);
    CHECK_EQ(px[0], 255);
    CHECK_EQ(px[1], 255);
    CHECK_EQ(px[2], 255);
    // After 150 ms the muzzle effect is over and the pulse shows again.
    r.eng.render(1200, px);
    CHECK(px[0] < 50);
}

TEST(pistol_charge_shot) {
    Rig r("charge_pistol");
    r.eng.power_on(0);
    r.rec.clear();
    // Tap: a shot on release.
    r.press(Button::Trigger, 1000);
    r.release(Button::Trigger, 1100, 100);
    CHECK_EQ(fire_sounds(r.rec), 1);
    CHECK_EQ(r.eng.ammo(), 11);
    // Hold: charge, then a big shot that uses 3.
    r.press(Button::Trigger, 2000);
    r.eng.button(Button::Trigger, ButtonEvent::Hold, 2800, 800);
    CHECK(r.rec.has("2800 play charge.wav ch=charge"));
    r.release(Button::Trigger, 3000, 1000);
    CHECK(r.rec.has("3000 stop charge"));
    CHECK(r.rec.has("3000 play big_shot.wav"));
    CHECK_EQ(r.eng.ammo(), 8);
    // Mode hold turns it off.
    r.eng.button(Button::Mode, ButtonEvent::Press, 4000);
    r.eng.button(Button::Mode, ButtonEvent::Hold, 4800, 800);
    CHECK(r.eng.stopping());
    r.eng.advance(6300);
    CHECK_EQ(r.rec.offs, 1);
}

TEST(pistol_turn_on_pull_is_not_a_shot) {
    // The board turns on with the trigger held. ButtonFsm gives no events for that pull, release included.
    Rig r("charge_pistol");
    ButtonFsm trig;
    trig.set_timing(r.eng.profile().timing);
    auto emit = [&](ButtonEvent e, int64_t t, uint32_t held, uint16_t rep) { r.eng.button(Button::Trigger, e, t, held, rep); };
    r.eng.power_on(0);
    trig.begin_held(0);
    trig.tick(500, emit);
    trig.set(false, 600, emit);
    trig.tick(2000, emit);
    r.eng.advance(2000);
    CHECK_EQ(fire_sounds(r.rec), 0);
    CHECK_EQ(r.eng.ammo(), 12);
    // The next pull is a shot.
    trig.set(true, 3000, emit);
    trig.set(false, 3100, emit);
    CHECK_EQ(fire_sounds(r.rec), 1);
}

TEST(profile_swap_while_on_keeps_what_fits) {
    Rig r("rifle");
    r.eng.power_on(0);
    r.click(Button::Mode, 100);
    r.click(Button::Mode, 600);
    CHECK_EQ(r.eng.mode(), 2);
    r.eng.set_profile(load_example_profile("charge_pistol"));
    CHECK_EQ(r.eng.mode(), 1);
    CHECK_EQ(r.eng.ammo(), 12);
}

TEST(mode_enter_loop_is_stopped) {
    Recorder rec;
    Engine eng(rec);
    Profile p;
    std::vector<Issue> is;
    CHECK(load_profile(R"({"name":"loop","rules":[{"when":"mode.enter","do":[{"mode":"next"}]},
                         {"when":"mode.click","do":[{"mode":"next"}]}],
                         "modes":[{"name":"a"},{"name":"b"}]})", p, is));
    CHECK_EQ(count_errors(is), 0);
    eng.set_profile(p);
    eng.power_on(0);
    eng.button(Button::Mode, ButtonEvent::Click, 100);  // would loop forever without the guard
    CHECK(rec.count_prefix("event mode.enter") <= 65);
    eng.advance(1000);
    CHECK(eng.on());
}

TEST(battery_and_usb_events) {
    Rig r("rifle");
    r.eng.power_on(0);
    r.eng.set_battery(3.6f, 100);
    CHECK_EQ(r.rec.count_prefix("battery.low"), 0);
    r.eng.set_battery(3.45f, 200);
    CHECK(r.rec.has("200 play low_battery.wav"));
    r.eng.set_battery(3.40f, 300);
    CHECK_EQ(r.rec.count_prefix("event battery.low"), 1);
    r.eng.set_usb(true, 400);
    r.eng.set_usb(true, 500);
    CHECK_EQ(r.rec.count_prefix("event usb.in"), 1);
}

TEST(same_seed_same_sounds) {
    std::vector<std::string> runs[2];
    for (int k = 0; k < 2; ++k) {
        Rig r("rifle");
        r.eng.set_seed(1234);
        r.eng.power_on(0);
        for (int i = 0; i < 10; ++i) {
            r.press(Button::Trigger, 1000 + i * 200);
            r.release(Button::Trigger, 1050 + i * 200, 50);
        }
        runs[k] = r.rec.sounds;
    }
    CHECK(runs[0] == runs[1]);
    int f1 = 0;
    for (const auto& s : runs[0])
        if (s == "fire1.wav") ++f1;
    CHECK(f1 > 0 && f1 < 10);  // both files get picked
}

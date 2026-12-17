// The behaviour engine (engine/engine.h): the example profiles, and small profiles for each rule of docs/blocks.md.
#include "check.h"
#include "helpers.h"
#include "engine/trace.h"

using namespace engine;

namespace {

struct Rig {
    Recorder rec;
    Engine eng{rec};
    // An example's name, or a profile's JSON text (starting with "{"). The profile must load without errors.
    explicit Rig(const std::string& profile) {
        eng.set_board(example_board());
        Profile p;
        std::vector<Issue> is;
        if (!profile.empty() && profile[0] == '{') load_profile(profile, p, is);
        else load_profile(read_example("profiles/" + profile + "/profile.json"), p, is);
        for (const auto& i : is)
            if (i.level == Level::Error) check::fail(__FILE__, __LINE__, "profile: " + i.where + ": " + i.msg);
        eng.set_profile(p);
        rec.prof = &eng.profile();
    }
    void press(Button b, int64_t t) { eng.button(b, ButtonEvent::Press, t); }
    void release(Button b, int64_t t, uint32_t held) { eng.button(b, ButtonEvent::Release, t, held); }
    void click(Button b, int64_t t) {
        press(b, t);
        release(b, t + 80, 80);
        eng.button(b, ButtonEvent::Click, t + 380, 80);
    }
    int var(const char* name) const { return eng.var(eng.profile().find_var(name)); }
    int page(const char* name) const { return eng.profile().find_page(name); }
};

int fire_sounds(const Recorder& r) {
    int n = 0;
    for (const auto& s : r.sounds)
        if (s == "fire1.wav" || s == "fire2.wav" || s == "fire3.wav") ++n;
    return n;
}

int count(const Recorder& r, const std::string& file) {
    int n = 0;
    for (const auto& s : r.sounds) n += s == file;
    return n;
}

}  // namespace

// ---- The rifle ----

TEST(rifle_boot_then_ready) {
    Rig r("rifle");
    r.eng.power_on(0);
    CHECK(r.eng.on());
    CHECK_EQ(r.var("ammo"), 30);
    CHECK(r.rec.has("0 play boot.wav"));
    CHECK(r.rec.has("0 page Boot start"));
    CHECK(r.rec.has("0 event boot [Boot]"));
    CHECK_EQ(r.eng.state_page(), r.page("Boot"));
    r.eng.advance(499);
    CHECK(!r.rec.has("500 play hum.wav loop ch=hum"));
    r.eng.advance(500);
    CHECK(r.rec.has("500 page Boot end"));
    CHECK(r.rec.has("500 page Ready start"));
    CHECK(r.rec.has("500 play hum.wav loop ch=hum"));
    // Ready's blocks have ended, but it is still the state.
    CHECK(r.rec.has("500 page Ready end"));
    CHECK_EQ(r.eng.state_page(), r.page("Ready"));
    CHECK_EQ(r.eng.threads(), 0);
}

TEST(rifle_single_burst_auto) {
    Rig r("rifle");
    r.eng.power_on(0);
    r.eng.advance(1000);
    r.rec.clear();

    // Single: one shot per press. Fire interrupts Ready, ends, and Ready comes back; its hum keeps going.
    r.press(Button::Trigger, 1000);
    CHECK_EQ(fire_sounds(r.rec), 1);
    CHECK_EQ(r.var("ammo"), 29);
    CHECK(r.rec.has("1000 page Ready stop"));
    CHECK(r.rec.has("1000 event trigger.press [Fire]"));
    CHECK(r.rec.has("1000 page Fire end"));
    CHECK(r.rec.has("1000 page Ready start"));
    CHECK_EQ(count(r.rec, "hum.wav"), 0);
    r.release(Button::Trigger, 1050, 50);
    r.eng.advance(2000);
    CHECK_EQ(fire_sounds(r.rec), 1);

    // Burst: the side button's click steps the mode; a press fires 3, 90 ms apart.
    r.click(Button::Side, 2000);
    CHECK_EQ(r.var("mode"), 1);
    CHECK(r.rec.has("2380 play mode.wav"));
    r.rec.clear();
    r.press(Button::Trigger, 3000);
    r.release(Button::Trigger, 3020, 20);
    r.eng.advance(3500);
    CHECK_EQ(fire_sounds(r.rec), 3);
    CHECK(r.rec.has("3090 play fire1.wav") || r.rec.has("3090 play fire2.wav"));
    CHECK(r.rec.has("3180 play fire1.wav") || r.rec.has("3180 play fire2.wav"));
    CHECK_EQ(r.var("ammo"), 26);

    // Auto: every 100 ms while the trigger is down.
    r.click(Button::Side, 4000);
    CHECK_EQ(r.var("mode"), 2);
    r.rec.clear();
    r.press(Button::Trigger, 5000);
    r.eng.advance(5449);
    r.release(Button::Trigger, 5450, 450);
    r.eng.advance(6000);
    CHECK_EQ(fire_sounds(r.rec), 5);  // 5000, 5100, 5200, 5300, 5400
    CHECK_EQ(r.var("ammo"), 21);
    CHECK(r.rec.has("5500 page Fire end"));

    // The mode wraps round to single.
    r.click(Button::Side, 7000);
    CHECK_EQ(r.var("mode"), 0);
}

TEST(rifle_empty_low_ammo_and_reload) {
    Rig r("rifle");
    r.eng.power_on(0);
    r.eng.advance(1000);
    r.click(Button::Side, 1000);
    r.click(Button::Side, 2000);  // auto
    r.rec.clear();
    r.press(Button::Trigger, 3000);
    r.eng.advance(7000);
    r.release(Button::Trigger, 7000, 4000);
    CHECK_EQ(fire_sounds(r.rec), 30);
    CHECK_EQ(r.var("ammo"), 0);
    CHECK_EQ(count(r.rec, "low_ammo.wav"), 1);  // "becomes ammo <= 6": once, as it turns true
    CHECK(r.rec.has("5300 event becomes [Low ammo]"));  // the 24th shot
    // Empty: a click, not a shot.
    r.press(Button::Trigger, 8000);
    r.release(Button::Trigger, 8050, 50);
    CHECK_EQ(fire_sounds(r.rec), 30);
    CHECK(r.rec.has("8000 play empty.wav"));
    // Hold the side button 800 ms: reload.
    r.press(Button::Side, 9000);
    r.eng.advance(9799);
    CHECK(!r.rec.has("9800 play reload.wav"));
    r.eng.advance(9800);
    CHECK(r.rec.has("9800 event side.held 800ms [Reload]"));
    CHECK(r.rec.has("9800 play reload.wav"));
    r.release(Button::Side, 10000, 1000);
    r.eng.advance(10149);
    CHECK_EQ(r.var("ammo"), 0);
    r.eng.advance(10150);
    CHECK_EQ(r.var("ammo"), 30);
}

TEST(rifle_idle_sleep_and_wake) {
    Rig r("rifle");
    r.eng.power_on(0);
    r.eng.advance(29999);
    CHECK(!r.eng.idle());
    r.eng.advance(30000);
    CHECK(r.eng.idle());
    CHECK(r.rec.has("30000 event idle 30000ms [Sleep]"));
    CHECK(r.rec.has("30000 stop hum"));
    CHECK_EQ(r.eng.state_page(), r.page("Sleep"));
    // Sleep waits for the side button, then hands back to Ready, whose hum starts again.
    r.press(Button::Side, 31000);
    CHECK(r.rec.has("31000 page Sleep end"));
    CHECK(r.rec.has("31000 play hum.wav loop ch=hum"));
    CHECK(!r.eng.idle());
    // A trigger press while asleep is a shot: Fire has the higher priority.
    r.eng.advance(70000);
    r.rec.clear();
    r.press(Button::Trigger, 70000);
    CHECK(r.rec.has("70000 page Sleep stop"));
    CHECK_EQ(fire_sounds(r.rec), 1);
}

TEST(rifle_shutdown) {
    Rig r("rifle");
    r.eng.power_on(0);
    r.eng.advance(1000);
    r.rec.clear();
    r.eng.request_off(2000);
    CHECK(r.eng.stopping());
    CHECK(r.rec.has("2000 event shutdown [Shutdown]"));
    CHECK(r.rec.has("2000 stop all"));
    CHECK(r.rec.has("2000 play shutdown.wav"));
    // Buttons do nothing while turning off.
    r.press(Button::Trigger, 2500);
    CHECK_EQ(fire_sounds(r.rec), 0);
    r.eng.advance(3499);
    CHECK_EQ(r.rec.offs, 0);
    r.eng.advance(3500);
    CHECK_EQ(r.rec.offs, 1);
    CHECK(!r.eng.on());
    // On again: variables start at their init.
    r.eng.power_on(5000);
    CHECK_EQ(r.var("ammo"), 30);
    CHECK_EQ(r.var("mode"), 0);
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
    // The bar follows ammo: 29 of 30 leaves the last LED part lit.
    CHECK(px[3 * 9 + 1] < 255 && px[3 * 9 + 1] > 16);
}

TEST(rifle_battery_and_usb_events) {
    Rig r("rifle");
    r.eng.power_on(0);
    r.eng.set_battery(3.9f, 100);
    r.eng.set_battery(3.45f, 200);
    CHECK(r.rec.has("200 event battery.low [Low battery]"));
    CHECK(r.rec.has("200 play low_battery.wav"));
    r.eng.set_battery(3.4f, 300);  // still low: once only
    CHECK_EQ(count(r.rec, "low_battery.wav"), 1);
    r.eng.set_usb(true, 400);
    CHECK(r.rec.has("400 event usb.in []"));
    CHECK_EQ(r.eng.battery_percent(), 12);  // 3.4 V: 3.3 V is 0 %, 4.15 V is 100 %
}

TEST(rifle_same_seed_same_sounds) {
    auto run = [](uint32_t seed) {
        Rig r("rifle");
        r.eng.set_seed(seed);
        r.eng.power_on(0);
        for (int i = 0; i < 20; ++i) {
            r.press(Button::Trigger, 1000 + i * 200);
            r.release(Button::Trigger, 1050 + i * 200, 50);
        }
        return r.rec.sounds;
    };
    CHECK(run(7) == run(7));
    CHECK(run(7) != run(8));
}

// ---- The charge pistol ----

TEST(pistol_tap_and_charge) {
    Rig r("charge_pistol");
    r.eng.power_on(0);
    r.eng.advance(1000);
    r.rec.clear();
    // Tap: a shot on release.
    r.press(Button::Trigger, 1000);
    CHECK_EQ(fire_sounds(r.rec), 0);
    r.release(Button::Trigger, 1100, 100);
    CHECK_EQ(fire_sounds(r.rec), 1);
    CHECK_EQ(r.var("ammo"), 11);
    // Hold: charge after 800 ms, then a big shot on release that uses 3.
    r.press(Button::Trigger, 2000);
    r.eng.advance(2800);
    CHECK(r.rec.has("2800 play charge.wav ch=charge"));
    r.release(Button::Trigger, 3000, 1000);
    CHECK(r.rec.has("3000 stop charge"));
    CHECK(r.rec.has("3000 play big_shot.wav"));
    CHECK_EQ(r.var("ammo"), 8);
    // Holding the side button turns it off: the shutdown page, then off 1.5 s later.
    r.press(Button::Side, 4000);
    r.eng.advance(4800);
    CHECK(r.eng.stopping());
    CHECK(r.rec.has("4800 play shutdown.wav"));
    r.eng.advance(6300);
    CHECK_EQ(r.rec.offs, 1);
}

TEST(pistol_interrupted_charge_runs_stopped_blocks) {
    Rig r("charge_pistol");
    r.eng.power_on(0);
    r.eng.advance(1000);
    r.press(Button::Trigger, 2000);
    r.eng.advance(2850);
    CHECK(r.rec.has("2800 play charge.wav ch=charge"));
    r.rec.clear();
    // A reload (priority 4) interrupts the charge (priority 3): Blast's stopped blocks stop the charge sound first.
    r.eng.start_page(r.page("Reload"), 2900);
    CHECK_EQ(r.rec.lines.size() >= 3, true);
    CHECK_EQ(r.rec.lines[0], std::string("2900 stop charge"));
    CHECK_EQ(r.rec.lines[1], std::string("2900 page Blast stop"));
    CHECK_EQ(r.rec.lines[2], std::string("2900 page Reload start"));
    CHECK(r.rec.has("2900 play reload.wav"));
    CHECK_EQ(r.var("ammo"), 12);
    // The release afterwards fires nothing.
    r.release(Button::Trigger, 3000, 1000);
    CHECK_EQ(fire_sounds(r.rec), 0);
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
    CHECK_EQ(r.var("ammo"), 12);
    // The next pull is a shot.
    trig.set(true, 3000, emit);
    trig.set(false, 3100, emit);
    CHECK_EQ(fire_sounds(r.rec), 1);
}

TEST(profile_swap_while_on_keeps_what_fits) {
    Rig r("rifle");
    r.eng.power_on(0);
    r.eng.advance(1000);
    r.click(Button::Side, 1000);
    for (int i = 0; i < 3; ++i) r.press(Button::Trigger, 2000 + i * 300), r.release(Button::Trigger, 2050 + i * 300, 50);
    r.eng.advance(4000);
    CHECK_EQ(r.var("ammo"), 21);
    r.eng.set_profile(load_example_profile("charge_pistol"));
    r.rec.prof = &r.eng.profile();
    CHECK_EQ(r.var("ammo"), 12);  // the pistol holds 12
    CHECK_EQ(r.var("mode"), 1);
    CHECK_EQ(r.eng.threads(), 0);
    r.eng.advance(4100);
    CHECK_EQ(r.eng.state_page(), r.page("Ready"));
    CHECK(r.rec.has("4100 page Ready start"));
}

// ---- The rules, one at a time ----

namespace {

const char* kPriorities = R"({
  "name": "Priorities",
  "vars": { "n": { "init": 0, "min": 0, "max": 100 } },
  "main": { "idle": "Idle", "starts": [
    { "on": "trigger.press", "page": "A" },
    { "on": "trigger.release", "page": "B" },
    { "on": "trigger.click", "page": "A", "restart": true },
    { "on": "side.press", "page": "C" },
    { "on": "side.release", "page": "Bg" },
    { "on": "side.click", "page": "Bg", "restart": true }
  ] },
  "pages": {
    "Idle": { "kind": "state", "priority": 1, "do": [ { "wait": 100000 } ] },
    "A": { "kind": "state", "priority": 2, "do": [ { "wait": 1000 } ], "stopped": [ { "change": "n", "by": 1 } ] },
    "B": { "kind": "state", "priority": 2, "do": [ { "wait": 1000 } ] },
    "C": { "kind": "state", "priority": 3, "do": [ { "wait": 1000 } ] },
    "Bg": { "kind": "background", "priority": 1, "do": [ { "wait": 1000 } ], "stopped": [ { "change": "n", "by": 10 } ] }
  }
})";

}  // namespace

TEST(interruption_rules) {
    Rig r(kPriorities);
    auto ev = [&](Button b, ButtonEvent e, int64_t t) { r.eng.button(b, e, t); };
    r.eng.power_on(0);
    CHECK(r.rec.has("0 page Idle start"));
    ev(Button::Trigger, ButtonEvent::Press, 100);  // higher: replaces
    CHECK(r.rec.has("100 page Idle stop"));
    CHECK(r.rec.has("100 page A start"));
    ev(Button::Trigger, ButtonEvent::Release, 200);  // equal, no restart: refused
    CHECK(r.rec.has("200 page B refused"));
    CHECK_EQ(r.eng.state_page(), r.page("A"));
    ev(Button::Trigger, ButtonEvent::Click, 300);  // equal with restart: A again, its stopped blocks first
    CHECK(r.rec.has("300 page A stop"));
    CHECK(r.rec.has("300 page A start"));
    CHECK_EQ(r.var("n"), 1);
    ev(Button::Side, ButtonEvent::Press, 400);  // higher
    CHECK(r.rec.has("400 page C start"));
    CHECK_EQ(r.var("n"), 2);
    ev(Button::Trigger, ButtonEvent::Click, 500);  // lower, even with restart: refused
    CHECK(r.rec.has("500 page A refused"));
    ev(Button::Side, ButtonEvent::Release, 600);  // background: alongside
    CHECK(r.rec.has("600 page Bg start"));
    CHECK(r.eng.running() == (std::vector<int>{r.page("C"), r.page("Bg")}));
    ev(Button::Side, ButtonEvent::Release, 700);  // already running, no restart
    CHECK(r.rec.has("700 page Bg refused"));
    ev(Button::Side, ButtonEvent::Click, 800);  // restart
    CHECK(r.rec.has("800 page Bg stop"));
    CHECK_EQ(r.var("n"), 12);
    // C ends at 1400 and hands over to Idle; Bg ends at 1800.
    r.eng.advance(2000);
    CHECK(r.rec.has("1400 page C end"));
    CHECK(r.rec.has("1400 page Idle start"));
    CHECK(r.rec.has("1800 page Bg end"));
    CHECK_EQ(r.eng.threads(), 1);
    // start_page (the web page's ▶) starts a page whatever the running state's priority.
    ev(Button::Side, ButtonEvent::Press, 2100);  // C, the highest
    r.eng.start_page(r.page("A"), 2200);
    CHECK(r.rec.has("2200 page C stop"));
    CHECK(r.rec.has("2200 page A start"));
    CHECK_EQ(r.eng.state_page(), r.page("A"));
}

TEST(thread_limit) {
    auto profile = [](int branches) {
        std::string br;
        for (int i = 0; i < branches; ++i) br += std::string(i ? "," : "") + "[{ \"wait\": 100 }]";
        return "{ \"name\": \"T\", \"vars\": { \"n\": 0 }, \"main\": { \"idle\": \"Idle\" }, \"pages\": { \"Idle\": { \"do\": ["
               "{ \"together\": [" + br + "] }, { \"set\": \"n\", \"to\": 1 } ] } } }";
    };
    {
        Rig r(profile(7));  // the page and 7 branches: 8 threads
        r.eng.power_on(0);
        CHECK_EQ(r.eng.threads(), 8);
        CHECK_EQ(r.var("n"), 0);
        r.eng.advance(100);
        CHECK_EQ(r.var("n"), 1);
        CHECK_EQ(r.eng.threads(), 0);
    }
    {
        Rig r(profile(8));  // one too many: the together is skipped
        r.eng.power_on(0);
        CHECK(r.rec.has("0 page Idle no room"));
        CHECK_EQ(r.var("n"), 1);
    }
}

TEST(sound_wait_until_done) {
    const char* json = R"({
      "name": "Sounds",
      "main": { "idle": "Idle", "starts": [ { "on": "trigger.press", "page": "Play" } ] },
      "pages": {
        "Idle": { "do": [] },
        "Play": { "kind": "background", "do": [
          { "sound": "a.wav", "wait": true },
          { "sound": "b.wav" },
          { "sound": "c.wav", "channel": "x", "wait": true },
          { "sound": "d.wav" },
          { "together": [ [ { "sound": "e.wav", "wait": true } ], [ { "wait": 50 }, { "stop": "E.WAV" } ] ] },
          { "together": [ [ { "sound": "f.wav", "channel": "x", "wait": true } ], [ { "wait": 20 }, { "sound": "g.wav", "channel": "x" } ] ] },
          { "sound": "h.wav" }
        ] }
      }
    })";
    Rig r(json);
    r.eng.power_on(0);
    r.press(Button::Trigger, 100);
    CHECK(r.rec.has("100 play a.wav"));
    r.eng.advance(500);
    CHECK_EQ(count(r.rec, "b.wav"), 0);
    r.eng.sound_done(99, 550);  // not one of ours
    CHECK_EQ(count(r.rec, "b.wav"), 0);
    r.eng.sound_done(r.rec.ids[0], 600);  // a ended
    CHECK(r.rec.has("600 play b.wav"));
    CHECK(r.rec.has("600 play c.wav ch=x"));
    r.eng.sound_done(r.rec.ids[2], 700);  // c ended
    CHECK(r.rec.has("700 play d.wav"));
    CHECK(r.rec.has("700 play e.wav"));
    r.eng.advance(750);  // stopping e by name ends its wait (case is ignored)
    CHECK(r.rec.has("750 stop E.WAV"));
    CHECK(r.rec.has("750 play f.wav ch=x"));
    // A new sound on the channel replaces f: its wait ends.
    r.eng.advance(800);
    CHECK(r.rec.has("770 play g.wav ch=x"));
    CHECK(r.rec.has("770 play h.wav"));

    // When the sink plays nothing (id 0), nothing waits.
    Rig q(json);
    q.rec.silent = true;
    q.eng.power_on(0);
    q.press(Button::Trigger, 100);
    CHECK(q.rec.has("100 play d.wav"));
    q.eng.advance(200);
    CHECK(q.rec.has("170 play h.wav"));
}

TEST(loop_on_channel_keeps_going) {
    const char* json = R"({
      "name": "Loop",
      "main": { "idle": "Idle", "starts": [ { "on": "trigger.press", "page": "Other" }, { "on": "side.press", "page": "Quiet" } ] },
      "pages": {
        "Idle": { "do": [ { "sound": "hum.wav", "loop": true, "channel": "hum" } ] },
        "Other": { "priority": 2, "do": [ { "sound": "x.wav" } ] },
        "Quiet": { "priority": 2, "do": [ { "stop": "hum" } ] }
      }
    })";
    Rig r(json);
    r.eng.power_on(0);
    r.press(Button::Trigger, 100);
    r.press(Button::Trigger, 200);
    CHECK_EQ(count(r.rec, "hum.wav"), 1);
    r.press(Button::Side, 300);  // stopped: the next time Idle runs, it starts again
    CHECK_EQ(count(r.rec, "hum.wav"), 2);
    // The board said the loop ended (the file could not be read, say): Idle plays it again next time.
    r.eng.sound_done(r.rec.ids.back(), 400);
    r.press(Button::Trigger, 500);
    CHECK_EQ(count(r.rec, "hum.wav"), 3);
}

TEST(together_any_and_all) {
    const char* json = R"({
      "name": "Together",
      "main": { "idle": "Idle" },
      "pages": { "Idle": { "do": [
        { "together": [ [ { "wait": 100 }, { "sound": "a.wav" } ], [ { "wait": 300 }, { "sound": "b.wav" } ] ], "until": "any" },
        { "sound": "c.wav" },
        { "together": [ [ { "wait": 100 }, { "sound": "d.wav" } ], [ { "wait": 300 }, { "sound": "e.wav" } ] ] },
        { "sound": "f.wav" },
        { "wait_until": [">=", "page_ms", 900] },
        { "sound": "g.wav" }
      ] } }
    })";
    Rig r(json);
    r.eng.power_on(0);
    r.eng.advance(2000);
    CHECK(r.rec.has("100 play a.wav"));
    CHECK(r.rec.has("100 play c.wav"));
    CHECK_EQ(count(r.rec, "b.wav"), 0);  // its branch was stopped
    CHECK(r.rec.has("200 play d.wav"));
    CHECK(r.rec.has("400 play e.wav"));
    CHECK(r.rec.has("400 play f.wav"));
    CHECK(r.rec.has("900 play g.wav"));  // page_ms counts from the page's start, in any branch
}

TEST(becomes_and_wait_until) {
    std::string json = R"({
      "name": "Becomes",
      "vars": { "n": { "init": 0, "min": 0, "max": 10 } },
      "main": { "idle": "Idle", "starts": [
        { "on": "trigger.press", "page": "Count" },
        { "on": "becomes", "if": [">=", "n", 3], "page": "Three" }
      ] },
      "pages": {
        "Idle": { "do": [
          { "wait_until": [">=", "n", 5] }, { "sound": "five.wav" },
          { "wait_until": [">=", "page_ms", 1000], "ms": 300 }, { "sound": "gave_up.wav" }
        ] },
        "Count": { "kind": "background", "do": [ { "change": "n", "by": 1 } ] },
        "Three": { "kind": "background", "do": [ { "sound": "three.wav" } ] }
      }
    })";
    Rig r(json);
    r.eng.power_on(0);
    for (int i = 1; i <= 6; ++i) r.press(Button::Trigger, i * 100);
    r.eng.advance(2000);
    CHECK_EQ(r.var("n"), 6);
    CHECK_EQ(count(r.rec, "three.wav"), 1);
    CHECK(r.rec.has("300 play three.wav"));
    CHECK(r.rec.has("500 play five.wav"));
    CHECK(r.rec.has("800 play gave_up.wav"));  // gave up at 500 + 300, before page_ms reached 1000

    // Already true when the board turns on: not a change, so nothing starts.
    const std::string from = "\"init\": 0";
    json.replace(json.find(from), from.size(), "\"init\": 4");
    Rig q(json);
    q.eng.power_on(0);
    q.eng.advance(100);
    CHECK_EQ(count(q.rec, "three.wav"), 0);
}

TEST(held_times_and_idle_times) {
    const char* json = R"({
      "name": "Held",
      "main": { "idle": "Idle", "starts": [
        { "on": "side.held", "ms": 500, "page": "H1" },
        { "on": "side.held", "ms": 1500, "page": "H2" },
        { "on": "idle", "s": 5, "page": "I5" },
        { "on": "idle", "s": 10, "page": "I10" }
      ] },
      "pages": {
        "Idle": { "do": [] },
        "H1": { "kind": "background", "do": [ { "sound": "h1.wav" } ] },
        "H2": { "kind": "background", "do": [ { "sound": "h2.wav" } ] },
        "I5": { "kind": "background", "do": [ { "sound": "i5.wav" } ] },
        "I10": { "kind": "background", "do": [ { "sound": "i10.wav" } ] }
      }
    })";
    Rig r(json);
    r.eng.power_on(0);
    r.press(Button::Side, 100);
    CHECK_EQ(r.eng.next_due(), 600);
    r.eng.advance(2000);
    CHECK(r.rec.has("600 play h1.wav"));
    CHECK(r.rec.has("1600 play h2.wav"));
    r.release(Button::Side, 2000, 1900);
    r.press(Button::Side, 3000);
    r.release(Button::Side, 4000, 1000);  // released before 1.5 s: no h2
    r.eng.advance(4500);
    CHECK_EQ(count(r.rec, "h2.wav"), 1);
    // Idle: 5 s and 10 s after the last input (the release at 4000), each once.
    r.eng.advance(20000);
    CHECK(r.rec.has("9000 play i5.wav"));
    CHECK(r.rec.has("14000 play i10.wav"));
    CHECK_EQ(count(r.rec, "i5.wav"), 1);
}

TEST(goto_end_and_stopped_skips_waits) {
    const char* json = R"({
      "name": "Goto",
      "vars": { "n": 0 },
      "main": { "idle": "Idle" },
      "pages": {
        "Idle": { "do": [ { "wait_for": "trigger.press" }, { "goto": "Other" } ],
                  "stopped": [ { "set": "n", "to": 99 } ] },
        "Other": { "do": [ { "sound": "o.wav" }, { "wait": 100 }, { "end": true }, { "sound": "never.wav" } ] }
      }
    })";
    Rig r(json);
    r.eng.power_on(0);
    r.press(Button::Trigger, 100);
    CHECK(r.rec.has("100 page Idle stop"));
    CHECK(r.rec.has("100 page Other start"));
    CHECK_EQ(r.var("n"), 0);  // goto does not run the stopped blocks
    CHECK(r.rec.has("100 play o.wav"));
    r.eng.advance(500);
    CHECK(r.rec.has("200 page Other end"));
    CHECK(r.rec.has("200 page Idle start"));
    CHECK_EQ(count(r.rec, "never.wav"), 0);
}

TEST(a_loop_without_a_wait_cannot_hang) {
    const char* json = R"({
      "name": "Spin",
      "vars": { "n": { "init": 0, "min": 0, "max": 1000000000 } },
      "main": { "idle": "Spin", "starts": [ { "on": "trigger.press", "page": "Ping" } ] },
      "pages": {
        "Spin": { "do": [ { "repeat_while": 1, "do": [ { "change": "n", "by": 1 } ] } ] },
        "Ping": { "kind": "background", "do": [ { "sound": "ping.wav" } ] }
      }
    })";
    Rig r(json);
    r.eng.power_on(0);
    const int first = r.var("n");
    CHECK(first > 50 && first <= Engine::kBudget);
    r.press(Button::Trigger, 10);
    CHECK(r.rec.has("10 play ping.wav"));
    CHECK(r.var("n") > first * 5);
    CHECK_EQ(r.eng.next_due(), 11);
}

TEST(lights_for_ms_and_bar_of_any_variable) {
    const char* json = R"({
      "name": "Lights",
      "vars": { "charge": { "init": 5, "min": 0, "max": 10 } },
      "main": { "idle": "Idle" },
      "pages": { "Idle": { "do": [
        { "light": "solid", "color": "#ff0000", "leds": "muzzle", "for_ms": 200 },
        { "light": "bar", "color": "#00ff00", "color2": "#000000", "leds": "bar", "value": "charge" }
      ] } }
    })";
    Rig r(json);
    r.eng.power_on(0);
    uint8_t px[30];
    r.eng.render(100, px);
    CHECK_EQ(px[0], 255);
    CHECK_EQ(px[3 * 3 + 1], 255);  // 7 bar LEDs at 5 of 10: 3.5 lit
    CHECK_EQ(px[3 * 6 + 1], 128);
    CHECK_EQ(px[3 * 9 + 1], 0);
    r.eng.render(200, px);
    CHECK_EQ(px[0], 0);  // for_ms has passed
}

// ---- By hand (the web page's Run, Fire and Stop; the console's eng.*) and the trace ----

TEST(inject_events_by_name) {
    Rig r("rifle");
    r.eng.power_on(0);
    r.eng.advance(5000);
    r.rec.clear();
    std::string err;
    CHECK(r.eng.inject("trigger.press", 5000, &err));
    CHECK(r.rec.has("5000 page Fire start"));
    CHECK(r.eng.button_down(Button::Trigger));  // as a real press: down until released
    CHECK(r.eng.inject("trigger.release", 5100, &err));
    CHECK(!r.eng.button_down(Button::Trigger));
    CHECK(!r.eng.inject("trigger.sneeze", 5200, &err));
    CHECK(err.find("no such event") != std::string::npos);
    CHECK(!r.eng.inject("shutdown", 5200, &err));
    CHECK(r.eng.on());
    CHECK(!r.eng.inject("trigger.held 12x", 5200, &err));
    r.eng.request_off(6000);
    r.eng.advance(9000);
    CHECK(!r.eng.inject("trigger.press", 9000, &err));
    CHECK_EQ(err, std::string("the engine is off"));
}

TEST(inject_held_and_idle_fire_the_start_blocks_times) {
    const char* json = R"({
      "name": "Held",
      "main": { "idle": "Idle", "starts": [
        { "on": "trigger.held", "ms": 500, "page": "Short" },
        { "on": "trigger.held", "ms": 2000, "page": "Long" },
        { "on": "idle", "s": 30, "page": "Nap" }
      ] },
      "pages": {
        "Idle": { "do": [] },
        "Short": { "kind": "background", "do": [ { "sound": "short.wav" } ] },
        "Long": { "kind": "background", "do": [ { "sound": "long.wav" } ] },
        "Nap": { "kind": "background", "do": [ { "sound": "nap.wav" } ] }
      }
    })";
    Rig r(json);
    r.eng.power_on(0);
    CHECK(r.eng.inject("trigger.held", 100));
    CHECK_EQ(count(r.rec, "short.wav"), 1);
    CHECK_EQ(count(r.rec, "long.wav"), 1);
    CHECK(r.eng.inject("trigger.held 2000ms", 200));
    CHECK_EQ(count(r.rec, "short.wav"), 1);
    CHECK_EQ(count(r.rec, "long.wav"), 2);
    CHECK(r.eng.inject("idle", 300));
    CHECK_EQ(count(r.rec, "nap.wav"), 1);
}

TEST(fire_start_runs_one_start_block) {
    const char* json = R"({
      "name": "Fire",
      "vars": { "armed": { "start": 0, "min": 0, "max": 1 } },
      "main": { "idle": "Idle", "starts": [
        { "on": "trigger.press", "page": "A" },
        { "on": "trigger.press", "page": "B" },
        { "on": "side.click", "if": "armed", "page": "B" },
        { "on": "side.press", "page": "Low" }
      ] },
      "pages": {
        "Idle": { "do": [] },
        "A": { "kind": "background", "do": [ { "sound": "a.wav" } ] },
        "B": { "kind": "background", "do": [ { "sound": "b.wav" } ] },
        "Hi": { "priority": 4, "do": [ { "wait": 5000 } ] },
        "Low": { "priority": 2, "do": [ { "sound": "low.wav" } ] }
      }
    })";
    Rig r(json);
    std::string err;
    CHECK(!r.eng.fire_start(1, 0, &err));
    CHECK_EQ(err, std::string("the engine is off"));
    r.eng.power_on(0);
    r.eng.advance(10);
    r.rec.clear();
    CHECK(r.eng.fire_start(1, 100, &err));  // B only, not A
    CHECK_EQ(count(r.rec, "b.wav"), 1);
    CHECK_EQ(count(r.rec, "a.wav"), 0);
    CHECK(!r.eng.fire_start(9, 200, &err));
    CHECK_EQ(err, std::string("no such start block"));
    CHECK(!r.eng.fire_start(2, 200, &err));  // its condition is false
    CHECK(err.find("condition") != std::string::npos);
    r.eng.set_var(0, 1, 250);
    CHECK(r.eng.fire_start(2, 300, &err));
    CHECK_EQ(count(r.rec, "b.wav"), 2);
    r.eng.start_page(3, 400);  // Hi, priority 4: Low (2) is refused
    r.rec.starts.clear();
    CHECK(!r.eng.fire_start(3, 500, &err));
    CHECK(err.find("not started") != std::string::npos);
    CHECK(!r.rec.starts.empty() && r.rec.starts.back().find("start 3 refused") != std::string::npos);
}

TEST(set_var_halt_page_and_stop_all) {
    std::string json = R"({
      "name": "Hand",
      "vars": { "n": { "init": 0, "min": 0, "max": 10 } },
      "main": { "idle": "Idle", "starts": [ { "on": "becomes", "if": [">=", "n", 3], "page": "Three" } ] },
      "pages": {
        "Idle": { "do": [ { "sound": "hum.wav", "loop": true, "channel": "hum" }, { "wait": 100000 } ] },
        "Three": { "kind": "background", "do": [ { "wait": 5000 } ], "stopped": [ { "set": "n", "to": 1 } ] }
      }
    })";
    Rig r(json);
    r.eng.power_on(0);
    CHECK(r.eng.set_var(r.eng.profile().find_var("n"), 50, 10));
    CHECK_EQ(r.var("n"), 10);  // within its limits
    CHECK_EQ(r.rec.vars.back(), std::string("10 var 0 10"));
    CHECK(r.rec.has("10 page Three start"));
    CHECK_EQ(r.rec.starts.back(), std::string("10 start 0 ok"));
    CHECK(!r.eng.set_var(5, 1, 10));
    CHECK(r.eng.halt_page(r.page("Three"), 20));
    CHECK(r.rec.has("20 page Three stop"));
    CHECK_EQ(r.var("n"), 1);  // its stopped blocks ran
    CHECK(!r.eng.halt_page(r.page("Three"), 30));
    r.rec.clear();
    r.eng.stop_all(40);
    CHECK(r.rec.has("40 page Idle stop"));
    CHECK(r.rec.has("40 stop all"));
    CHECK(r.rec.has("40 page Idle start"));  // the Idle page starts again
}

TEST(snapshot_paths_follow_the_file) {
    const char* json = R"({
      "name": "Paths",
      "vars": { "x": 0 },
      "main": { "idle": "Idle", "starts": [ { "on": "trigger.press", "page": "P" } ] },
      "pages": {
        "Idle": { "do": [ { "wait_for": "side.press" } ] },
        "P": { "priority": 2, "do": [
          { "nope": 1 },
          { "wait": 100 },
          { "if": [">", 1, 0], "then": [ { "set": "x", "to": 1 }, { "wait": 200 } ] },
          { "repeat": 2, "do": [ { "wait": 50 } ] },
          { "together": [ [ { "wait": 30 } ], [ { "wait": 40 }, { "play": "x" }, { "sound": "s.wav", "wait": true } ] ] }
        ] }
      }
    })";
    Recorder rec;
    Engine eng(rec);
    Profile p;
    std::vector<Issue> is;
    load_profile(json, p, is);
    CHECK_EQ(count_errors(is), 2);  // { "nope": 1 } and { "play": "x" } are left out
    eng.set_profile(p);
    rec.prof = &eng.profile();
    eng.power_on(0);
    auto v = eng.snapshot(0);
    CHECK_EQ(v.size(), size_t(1));
    if (v.size() != 1) return;
    CHECK_EQ(v[0].path, std::string("do.0"));
    CHECK_EQ(std::string(v[0].wait), std::string("event"));
    CHECK_EQ(v[0].event, std::string("side.press"));
    eng.button(Button::Trigger, ButtonEvent::Press, 1000);
    v = eng.snapshot(1030);
    CHECK_EQ(v.size(), size_t(1));
    if (v.size() != 1) return;
    CHECK_EQ(v[0].page, eng.profile().find_page("P"));
    CHECK_EQ(v[0].path, std::string("do.1"));  // the file's index: block 0 could not be read
    CHECK_EQ(std::string(v[0].wait), std::string("time"));
    CHECK_EQ(v[0].left_ms, int64_t(70));
    eng.advance(1100);
    v = eng.snapshot(1100);
    CHECK_EQ(v[0].path, std::string("do.2.then.1"));
    CHECK_EQ(v[0].left_ms, int64_t(200));
    eng.advance(1300);
    v = eng.snapshot(1300);
    CHECK_EQ(v[0].path, std::string("do.3.do.0"));
    eng.advance(1400);
    v = eng.snapshot(1400);
    CHECK_EQ(v.size(), size_t(3));
    if (v.size() != 3) return;
    CHECK_EQ(v[0].path, std::string("do.4"));
    CHECK_EQ(std::string(v[0].wait), std::string("together"));
    CHECK_EQ(v[1].path, std::string("do.4.together.0.0"));
    CHECK_EQ(v[2].path, std::string("do.4.together.1.0"));
    CHECK_EQ(v[1].parent, v[0].thread);
    eng.advance(1440);
    v = eng.snapshot(1440);
    CHECK_EQ(v.size(), size_t(2));
    if (v.size() != 2) return;
    CHECK_EQ(v[1].path, std::string("do.4.together.1.2"));  // the file's index again: { "play" } was left out
    CHECK_EQ(std::string(v[1].wait), std::string("sound"));
    CHECK(v[1].sound != 0u);
    CHECK_EQ(rec.vars.size(), size_t(1));
}

TEST(trace_records_and_snapshots) {
    Rig r("rifle");
    Trace tr(4);
    const Profile& p = r.eng.profile();
    tr.start(10, p, 0, true);
    tr.page(10, p, r.page("Fire"), PageEvent::Refused);
    tr.sound(11, "fire1.wav", 7);
    tr.done(300, 7);
    tr.var(12, p, p.find_var("ammo"), 29);
    CHECK_EQ(tr.pending(), size_t(4));
    CHECK_EQ(tr.dropped(), 1u);  // the oldest went
    std::string js;
    write_json(tr.take(2), js);
    CHECK_EQ(js, std::string(R"([{"k":"page","t":10,"page":"Fire","what":"refused"},{"k":"sound","t":11,"file":"fire1.wav","id":7}])"));
    CHECK_EQ(tr.pending(), size_t(2));

    r.eng.power_on(0);
    r.eng.advance(5000);
    r.eng.set_var(p.find_var("mode"), 1, 5000);  // burst: Fire waits 90 ms between shots
    r.press(Button::Trigger, 5000);
    uint8_t px[30] = {255, 0, 16};
    Value s = Trace::snapshot(r.eng, 5001, px, 10);
    CHECK_EQ(s["state"].as_string(), std::string("Fire"));
    CHECK_EQ(s["vars"]["ammo"].as_number(), 29.0);
    CHECK_EQ(s["leds"].as_string().substr(0, 6), std::string("ff0010"));
    CHECK(s["threads"].items().size() >= 1u);
    if (s["threads"].items().empty()) return;
    const Value& t0 = s["threads"].items()[0];
    CHECK_EQ(t0["page"].as_string(), std::string("Fire"));
    CHECK_EQ(t0["path"].as_string(), std::string("do.3.then.0.do.0"));
    CHECK_EQ(t0["wait"].as_string(), std::string("time"));
    CHECK_EQ(t0["left"].as_number(), 89.0);
    CHECK(tr.changed(s));
    CHECK(!tr.changed(Trace::snapshot(r.eng, 5002, px, 10)));  // only the time left differs
    px[0] = 0;
    CHECK(tr.changed(Trace::snapshot(r.eng, 5002, px, 10)));
}

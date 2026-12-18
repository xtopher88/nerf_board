// Profile and config.json loading and checking (engine/profile.h).
#include <fstream>
#include <sstream>

#include "check.h"
#include "engine/profile.h"
#include "helpers.h"

using namespace engine;

namespace {

std::string issues_text(const std::vector<Issue>& v) {
    std::string s;
    for (const auto& i : v) s += (i.level == Level::Error ? "E " : "W ") + i.where + ": " + i.msg + "\n";
    return s;
}

bool has_issue(const std::vector<Issue>& v, const char* where_part, const char* msg_part) {
    for (const auto& i : v)
        if (i.where.find(where_part) != std::string::npos && i.msg.find(msg_part) != std::string::npos) return true;
    return false;
}

}  // namespace

TEST(examples_load_without_issues) {
    for (const char* name : {"rifle", "charge_pistol"}) {
        Profile p;
        std::vector<Issue> issues;
        CHECK(load_profile(read_example(std::string("profiles/") + name + "/profile.json"), p, issues));
        CHECK_EQ(issues_text(issues), std::string());
        CHECK(!p.pages.empty());
        CHECK(p.idle_page >= 0);
        BoardConfig board;
        std::vector<Issue> bi;
        Value cfg;
        CHECK(parse_json(read_example("config.json"), cfg));
        load_board_config(cfg, board, bi);
        CHECK_EQ(issues_text(bi), std::string());
        check_profile_on_board(p, board, bi);
        CHECK_EQ(issues_text(bi), std::string());
    }
}

TEST(rifle_model) {
    Profile p = load_example_profile("rifle");
    CHECK_EQ(p.name, std::string("Rifle"));
    CHECK_EQ(p.buttons[1], std::string("Side"));
    CHECK_EQ(p.vars.size(), static_cast<size_t>(2));
    CHECK_EQ(p.vars[0].name, std::string("ammo"));
    CHECK_EQ(p.vars[0].init, 30);
    CHECK_EQ(p.vars[0].max, 30);
    CHECK_EQ(p.vars[1].max, 2);
    CHECK_EQ(p.motions.size(), static_cast<size_t>(5));
    CHECK(p.motions[0].type == MotionType::Spike);
    CHECK_EQ(p.motions[0].axis, 0);
    CHECK_EQ(p.motions[0].sign, -1);
    CHECK(p.motions[3].type == MotionType::Tilt);
    CHECK(!p.motions[3].above);
    CHECK_EQ(p.pages[static_cast<size_t>(p.idle_page)].name, std::string("Ready"));
    // Start blocks: in order, with their events and pages.
    CHECK(p.starts[0].event.ev == Ev::Boot);
    CHECK(p.starts[2].event.ev == Ev::Press && p.starts[2].event.arg == 0 && p.starts[2].restart && p.starts[2].has_cond);
    CHECK_EQ(p.pages[static_cast<size_t>(p.starts[2].page)].name, std::string("Fire"));
    CHECK(p.starts[5].event.ev == Ev::Held && p.starts[5].event.arg == 1 && p.starts[5].event.ms == 800u);
    CHECK(p.starts[11].event.ev == Ev::Becomes);
    CHECK(p.starts[12].event.ev == Ev::Idle && p.starts[12].event.ms == 30000u);
    // Pages: kind, priority, blocks.
    const Page& fire = p.pages[static_cast<size_t>(p.find_page("Fire"))];
    CHECK(fire.state);
    CHECK_EQ(fire.priority, 3);
    CHECK_EQ(fire.blocks.size(), static_cast<size_t>(5));
    CHECK(fire.blocks[0].kind == BlockKind::Sound && fire.blocks[0].files.size() == 2);
    CHECK(fire.blocks[2].kind == BlockKind::Change && fire.blocks[2].var == 0);
    CHECK(fire.blocks[4].kind == BlockKind::If);
    CHECK(fire.blocks[4].body[1].kind == BlockKind::RepeatWhile);
    const Page& flash = p.pages[static_cast<size_t>(p.find_page("Recoil flash"))];
    CHECK(!flash.state);
    const Page& ready = p.pages[static_cast<size_t>(p.idle_page)];
    CHECK(ready.blocks[1].body[0].light.fx == Fx::Bar && ready.blocks[1].body[0].light.value == 0);
}

TEST(profile_problems_are_listed) {
    Profile p;
    std::vector<Issue> is;
    CHECK(load_profile(R"({
      "format": "blaster-fx-profile/2",
      "name": "Broken",
      "colour": "red",
      "vars": { "ammo": { "init": 50, "min": 0, "max": 10 }, "pitch": 1, "Big": 2 },
      "motions": { "flip": { "type": "spin" } },
      "main": {
        "idle": "Ready",
        "starts": [
          { "on": "trigger.squeeze", "page": "Fire" },
          { "on": "trigger.press", "page": "Nowhere" },
          { "on": "becomes", "page": "Fire" },
          { "on": "side.held", "ms": 600, "if": [">", "lives", 0], "page": "Fire" },
          { "on": "trigger.press", "page": "Fire" }
        ]
      },
      "pages": {
        "Ready": { "kind": "background", "do": [ { "light": "glow" } ] },
        "Fire": { "kind": "state", "priority": 9, "do": [
          { "sound": "fire.mp3", "gain": 2 },
          { "wiggle": true },
          { "change": "mode", "by": 1 },
          { "change": "ammo", "by": -1, "wrap": true },
          { "goto": "Nowhere" },
          { "wait_for": "side.held" },
          { "if": ["?", 1, 2], "then": [] },
          { "together": [] }
        ], "stopped": [ { "wait": 100 } ] },
        "Orphan": { "do": [] }
      }
    })", p, is));
    const std::string t = issues_text(is);
    CHECK(has_issue(is, "Profile", "\"colour\" is not a setting"));
    CHECK(has_issue(is, "Variable ammo", "init 50 is outside"));
    CHECK_EQ(p.vars[0].init, 10);
    CHECK(has_issue(is, "Variable pitch", "is a reading"));
    CHECK(has_issue(is, "Variable Big", "lower-case"));
    CHECK(has_issue(is, "Motion flip", "unknown type \"spin\""));
    CHECK(has_issue(is, "Main, start 1", "unknown event \"trigger.squeeze\""));
    CHECK(has_issue(is, "Main, start 2", "no page called \"Nowhere\""));
    CHECK(has_issue(is, "Main, start 3", "becomes needs a condition"));
    CHECK(has_issue(is, "Main, start 4", "\"lives\" is not a variable"));
    CHECK_EQ(p.starts.size(), static_cast<size_t>(1));  // only the last is usable
    CHECK(has_issue(is, "Main", "should be a state page"));
    CHECK(has_issue(is, "Page Ready, block 1", "unknown light effect \"glow\""));
    CHECK(has_issue(is, "Page Fire", "priority 9 is outside 1 to 5"));
    CHECK(has_issue(is, "Page Fire, block 1", "the board plays .wav files"));
    CHECK(has_issue(is, "Page Fire, block 1", "gain 2 is outside"));
    CHECK(has_issue(is, "Page Fire, block 2", "unknown block"));
    CHECK(has_issue(is, "Page Fire, block 3", "no variable called \"mode\""));
    CHECK(!has_issue(is, "Page Fire, block 4", "wraps"));  // ammo has min and max
    CHECK(has_issue(is, "Page Fire, block 5", "no page called \"Nowhere\""));
    CHECK(has_issue(is, "Page Fire, block 6", "cannot wait for \"side.held\""));
    CHECK(has_issue(is, "Page Fire, block 7", "\"?\" is not an operator"));
    CHECK(has_issue(is, "Page Fire, block 8", "list of branches"));
    CHECK(has_issue(is, "Page Fire, when stopped", "runs all at once"));
    CHECK(has_issue(is, "Page Orphan", "nothing starts this page"));
    CHECK(!has_issue(is, "Page Fire", "nothing starts"));
    CHECK_EQ(p.pages[1].priority, 5);
    CHECK_EQ(p.pages[1].blocks.size(), static_cast<size_t>(2));  // the sound, and the change of ammo
    if (count_errors(is) == 0) std::printf("%s", t.c_str());
}

TEST(profile_format_1_is_refused) {
    Profile p;
    std::vector<Issue> is;
    CHECK(load_profile(R"({ "format": "blaster-fx-profile/1", "name": "Old", "modes": [] })", p, is));
    CHECK(has_issue(is, "Profile", "format 1"));
    CHECK(has_issue(is, "Profile", "\"modes\" is not a setting"));
}

TEST(profile_nesting_is_limited) {
    std::string deep = "[{ \"wait\": 1 }]";
    for (int i = 0; i < kMaxNesting; ++i) deep = "[{ \"repeat\": 2, \"do\": " + deep + " }]";
    Profile p;
    std::vector<Issue> is;
    load_profile("{ \"name\": \"Deep\", \"main\": { \"idle\": \"A\" }, \"pages\": { \"A\": { \"do\": " + deep + " } } }", p, is);
    CHECK(has_issue(is, "Page A", "nested more than"));
}

TEST(profile_syntax_error_is_reported) {
    Profile p;
    std::vector<Issue> is;
    CHECK(!load_profile("{\n  \"name\": \"x\",\n  \"main\" {}\n}", p, is));
    CHECK_EQ(is.size(), static_cast<size_t>(1));
    CHECK(is[0].msg.find("line 3") != std::string::npos);
}

TEST(expressions_read_and_write_back) {
    Profile p;
    std::vector<Issue> is;
    load_profile(R"({ "vars": { "ammo": { "min": 0, "max": 9 } }, "main": { "idle": "A" }, "pages": { "A": {} } })", p, is);
    const char* ok[] = {
        "3",
        "\"ammo\"",
        "\"ammo.max\"",
        "\"side.held_ms\"",
        "\"page_ms\"",
        "[\">\",\"ammo\",0]",
        "[\"and\",[\">=\",\"trigger.held_ms\",800],[\">=\",\"ammo\",3],[\"not\",[\"==\",\"usb\",1]]]",
        "[\"+\",1,2,3]",
        "[\"random\",1,6]",
    };
    for (const char* src : ok) {
        Value v;
        CHECK(parse_json(src, v));
        Expr e;
        std::string err;
        CHECK(parse_expr(v, p, e, &err));
        std::string back;
        write_json(expr_to_json(e, p), back);
        CHECK_EQ(back, std::string(src));
    }
    const char* bad[][2] = {
        {"\"lives\"", "not a variable"},
        {"[\"not\",1,2]", "takes 1 value"},
        {"[\"-\",1]", "takes 2 values"},
        {"[\"+\",1]", "takes at least 2"},
        {"{}", "should be a number"},
        {"\"trigger.up\"", "not a variable"},
    };
    for (const auto& b : bad) {
        Value v;
        CHECK(parse_json(b[0], v));
        Expr e;
        std::string err;
        CHECK(!parse_expr(v, p, e, &err));
        CHECK(err.find(b[1]) != std::string::npos);
    }
    EventRef ev;
    CHECK(parse_event(p, "side.double", ev) && ev.ev == Ev::Double && ev.arg == 1);
    CHECK(!parse_event(p, "mode.press", ev));  // the second button is "side"
    CHECK(!parse_event(p, "motion.rack", ev));  // no such motion here
    CHECK_EQ(event_name(p, EventRef{Ev::Held, 0, 500}), std::string("trigger.held"));
}

TEST(led_lists_and_groups) {
    BoardConfig b;
    b.led_count = 10;
    b.groups = {{"muzzle", "0-2"}, {"bar", "3-9"}, {"tip", "9"}};
    auto v = resolve_leds("muzzle", b);
    CHECK_EQ(v.size(), static_cast<size_t>(3));
    v = resolve_leds("muzzle, tip, 5", b);
    CHECK_EQ(v.size(), static_cast<size_t>(5));
    CHECK_EQ(v.back(), 9);
    v = resolve_leds("8-20", b);  // clipped to the board
    CHECK_EQ(v.size(), static_cast<size_t>(2));
    v = resolve_leds("", b);
    CHECK_EQ(v.size(), static_cast<size_t>(10));
    std::string unknown;
    v = resolve_leds("barrel", b, &unknown);
    CHECK_EQ(unknown, std::string("barrel"));
    CHECK_EQ(v.size(), static_cast<size_t>(10));
    CHECK(leds_spec_ok("0-2,7"));
    CHECK(leds_spec_ok("muzzle,bar"));
    CHECK(!leds_spec_ok("0-"));
    CHECK(!leds_spec_ok("Muzzle!"));
}

TEST(board_config_reading) {
    Value v;
    CHECK(parse_json(R"({
      "leds": { "count": 14, "max_ma": 900, "groups": { "muzzle": "0-2", "Bad": "1", "bar": "x" } },
      "imu": { "mount": { "forward": "-y", "up": "-z" }, "gyro_bias_dps": [0.5, -1, 2] }
    })", v));
    BoardConfig b;
    std::vector<Issue> is;
    load_board_config(v, b, is);
    CHECK_EQ(b.led_count, 14);
    CHECK_EQ(b.max_ma, 400u);  // the firmware's ceiling
    CHECK(has_issue(is, "leds", "max_ma 900 is outside"));
    CHECK(has_issue(is, "groups.Bad", "lower-case"));
    CHECK(has_issue(is, "groups.bar", "should be LED numbers"));
    CHECK_EQ(b.groups.size(), static_cast<size_t>(1));
    CHECK(b.mount_set);
    // forward = -y: a sensor reading along -y is +x in prop axes
    float in[3] = {0, -1, 0}, out[3];
    b.mount.apply(in, out);
    CHECK_NEAR(out[0], 1, 1e-6);
    float up[3] = {0, 0, -1};
    b.mount.apply(up, out);
    CHECK_NEAR(out[2], 1, 1e-6);
    CHECK_NEAR(b.gyro_bias_dps[1], -1, 1e-6);

    // The matrix form round-trips through mount_to_json.
    Value cfg = Value::object();
    cfg.set("imu", mount_to_json(b.mount, b.gyro_bias_dps));
    BoardConfig b2;
    std::vector<Issue> is2;
    load_board_config(cfg, b2, is2);
    CHECK(is2.empty());
    CHECK(b2.mount_set);
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 3; ++k) CHECK_NEAR(b2.mount.m[r][k], b.mount.m[r][k], 1e-4);
}

TEST(board_config_led_type_and_order) {
    auto load = [](const char* json, BoardConfig& b, std::vector<Issue>& is) {
        Value v;
        CHECK(parse_json(json, v));
        load_board_config(v, b, is);
    };
    {
        BoardConfig b;
        std::vector<Issue> is;
        load(R"({ "leds": { "count": 10 } })", b, is);
        CHECK(is.empty());
        CHECK_EQ(b.led_type, std::string(""));  // the firmware's default
        CHECK_EQ(b.led_order, std::string(""));
    }
    {
        BoardConfig b;
        std::vector<Issue> is;
        load(R"({ "leds": { "type": "3-wire", "order": "rgb" } })", b, is);
        CHECK(is.empty());
        CHECK_EQ(b.led_type, std::string("ws2812b"));
        CHECK_EQ(b.led_order, std::string("RGB"));
    }
    {
        BoardConfig b;
        std::vector<Issue> is;
        load(R"({ "leds": { "type": "4 Wire" } })", b, is);
        CHECK(is.empty());
        CHECK_EQ(b.led_type, std::string("apa102"));
    }
    {
        BoardConfig b;
        std::vector<Issue> is;
        load(R"({ "leds": { "type": "SK6812W", "order": "GRBW" } })", b, is);
        CHECK(is.empty());
        CHECK_EQ(b.led_type, std::string("sk6812_rgbw"));
        CHECK_EQ(b.led_order, std::string("GRBW"));
    }
    {
        BoardConfig b;
        std::vector<Issue> is;
        load(R"({ "leds": { "type": "ws2815", "order": "RRB" } })", b, is);
        CHECK(has_issue(is, "leds.type", "\"ws2815\" is not an LED type"));
        CHECK(has_issue(is, "leds.order", "uses R twice"));
        CHECK_EQ(b.led_type, std::string(""));
        CHECK_EQ(b.led_order, std::string(""));
    }
    {
        BoardConfig b;
        std::vector<Issue> is;
        load(R"({ "leds": { "type": "apa102", "order": "BGRW" } })", b, is);
        CHECK(has_issue(is, "leds.order", "has W"));
        CHECK_EQ(b.led_order, std::string(""));
    }
    for (const char* bad : {"custom", "5-wire", ""}) CHECK_EQ(led_type_canonical(bad), std::string(""));
}

TEST(board_config_sound) {
    BoardConfig b;
    std::vector<Issue> is;
    Value v;
    CHECK(parse_json(R"({ "profile": "rifle" })", v));
    load_board_config(v, b, is);
    CHECK_NEAR(b.volume, 1, 1e-6);  // no sound section: full volume (times the firmware's ceiling)
    CHECK(is.empty());

    CHECK(parse_json(R"({ "sound": { "volume": 0.35 } })", v));
    load_board_config(v, b, is);
    CHECK_NEAR(b.volume, 0.35, 1e-6);
    CHECK(is.empty());

    CHECK(parse_json(R"({ "sound": { "volume": 1.5, "bass": 2 } })", v));
    load_board_config(v, b, is);
    CHECK_NEAR(b.volume, 1, 1e-6);  // clamped, with a warning
    CHECK(has_issue(is, "sound", "volume 1.5 is outside"));
    CHECK(has_issue(is, "sound", "\"bass\" is not a setting"));

    is.clear();
    CHECK(parse_json(R"({ "sound": { "volume": "loud" } })", v));
    load_board_config(v, b, is);
    CHECK_NEAR(b.volume, 1, 1e-6);
    CHECK(has_issue(is, "sound", "should be a number"));

    is.clear();
    CHECK(parse_json(R"({ "sound": 0.5 })", v));
    load_board_config(v, b, is);
    CHECK(has_issue(is, "sound", "should be an object"));
}

TEST(board_check_warns_about_missing_groups) {
    Profile p = load_example_profile("rifle");
    BoardConfig b;  // no groups
    std::vector<Issue> is;
    check_profile_on_board(p, b, is);
    CHECK(has_issue(is, "Page Ready, block 1", "no LED group \"muzzle\""));
    CHECK(has_issue(is, "Page Ready, block 2.1", "no LED group \"bar\""));
    CHECK(has_issue(is, "Page Ready, block 2.else.1", "no LED group \"bar\""));
}

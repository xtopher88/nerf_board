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
        CHECK(!p.modes.empty());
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
    CHECK_EQ(p.capacity, 30);
    CHECK_EQ(p.low, 6);
    CHECK_EQ(p.modes.size(), static_cast<size_t>(3));
    CHECK_EQ(p.modes[1].rules[0].repeat.times, 3);
    CHECK_EQ(p.modes[1].rules[0].repeat.every_ms, 90u);
    CHECK(p.modes[2].rules[0].repeat.while_held);
    CHECK_EQ(p.modes[2].rules[0].repeat.times, 0);
    CHECK_EQ(p.motions.size(), static_cast<size_t>(5));
    CHECK(p.motions[0].type == MotionType::Spike);
    CHECK_EQ(p.motions[0].axis, 0);
    CHECK_EQ(p.motions[0].sign, -1);
    CHECK(p.motions[3].type == MotionType::Tilt);
    CHECK(!p.motions[3].above);
    CHECK_NEAR(p.motions[3].deg, -60, 0);
    CHECK(event_known(p, "motion.holster.end"));
    CHECK(!event_known(p, "motion.rack.end"));
    CHECK(!event_known(p, "trigger.squeeze"));
}

TEST(profile_problems_are_listed) {
    const char* text = R"({
      "name": "Broken",
      "colour": 1,
      "motions": { "Bad Name": { "type": "spike" }, "w": { "type": "wobble" } },
      "sequences": { "s": [ { "wait": -5 }, { "light": "glow" } ] },
      "rules": [
        { "when": "trigger.squeeze", "do": [ { "sound": "x.wav" } ] },
        { "when": "trigger.press", "if": "ammo >> 2", "do": [ { "sound": "x.mp3" } ] },
        { "when": "trigger.press", "if": "speed > 2", "do": [] },
        { "when": "boot", "do": [ { "mode": "Nope" }, { "run": "nope" }, { "ammo": "lots" }, { "light": "flash", "color": "red", "leds": "0-a" } ] },
        { "when": "boot", "repeat": { "while_held": true }, "do": [ { "stop": "all" } ] }
      ],
      "modes": []
    })";
    Profile p;
    std::vector<Issue> is;
    CHECK(load_profile(text, p, is));
    CHECK(has_issue(is, "Profile", "\"colour\" is not a setting"));
    CHECK(has_issue(is, "Motion Bad Name", "lower-case"));
    CHECK(has_issue(is, "Motion w", "unknown type \"wobble\""));
    CHECK(has_issue(is, "Sequence s, action 1", "wait needs a time"));
    CHECK(has_issue(is, "Sequence s, action 2", "unknown light effect \"glow\""));
    CHECK(has_issue(is, "Every mode, rule 1", "unknown event \"trigger.squeeze\""));
    CHECK(has_issue(is, "Every mode, rule 2", "can't read"));
    CHECK(has_issue(is, "Every mode, rule 2, action 1", "the board plays .wav files"));
    CHECK(has_issue(is, "Every mode, rule 3", "\"speed\" is not a value"));
    CHECK(has_issue(is, "Every mode, rule 3", "does nothing"));
    CHECK(has_issue(is, "Every mode, rule 4, action 1", "no mode called \"Nope\""));
    CHECK(has_issue(is, "Every mode, rule 4, action 2", "no sequence called \"nope\""));
    CHECK(has_issue(is, "Every mode, rule 4, action 3", "ammo should be a number"));
    CHECK(has_issue(is, "Every mode, rule 4, action 4", "colour \"red\""));
    CHECK(has_issue(is, "Every mode, rule 4, action 4", "LEDs \"0-a\""));
    CHECK(has_issue(is, "Every mode, rule 5", "only works with trigger and mode"));
    CHECK(has_issue(is, "Profile", "needs at least one mode"));
    // The rules that could be read are kept; those with errors in "when" or "if" are left out.
    CHECK_EQ(p.rules.size(), static_cast<size_t>(2));
    CHECK_EQ(p.rules[0].source_index, 3);
    CHECK_EQ(p.rules[0].actions.size(), static_cast<size_t>(1));  // only the light could be read (colour defaulted)
}

TEST(profile_syntax_error_is_reported) {
    Profile p;
    std::vector<Issue> is;
    CHECK(!load_profile("{\n \"name\": \"x\",\n}", p, is));
    CHECK_EQ(is.size(), static_cast<size_t>(1));
    CHECK(is[0].msg.find("line 3") != std::string::npos);
}

TEST(conditions) {
    Condition c;
    std::string err;
    CHECK(c.parse("held_ms >= 800 and ammo >= 3 or battery < 3.4", &err));
    Vars v;
    v[Var::HeldMs] = 900;
    v[Var::Ammo] = 3;
    v[Var::Battery] = 3.9;
    CHECK(c.eval(v));
    v[Var::Ammo] = 2;
    CHECK(!c.eval(v));
    v[Var::Battery] = 3.3;
    CHECK(c.eval(v));
    CHECK(c.parse("", &err));
    CHECK(c.eval(v));
    CHECK(c.parse("pitch > -10.5", &err));
    v[Var::Pitch] = -10;
    CHECK(c.eval(v));
    CHECK(c.parse("AMMO == 0", &err));  // names are not case-sensitive
    CHECK(!c.parse("ammo => 1", &err));
    CHECK(!c.parse("ammo > ", &err));
    CHECK(!c.parse("ammo > 1x", &err));
    CHECK(!c.parse("ammo > 1 and", &err));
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
    CHECK(has_issue(is, "Sequence ready, action 1", "no LED group \"muzzle\""));
    CHECK(!is.empty());
}

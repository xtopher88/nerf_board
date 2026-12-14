// Profiles (docs/modes.md) and the parts of the board's config.json the engine uses: the data model, loading and
// checking.
//
// Loading never stops at the first problem: it reads everything it can, lists every problem as an Issue, and leaves
// out only the parts it cannot use (a rule with an unknown event, an action it cannot read). The page shows the
// issues as the user types; the board writes them to system/log.txt.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "engine/value.h"

namespace engine {

inline constexpr const char* kProfileFormat = "blaster-fx-profile/1";

// ---- Issues ----

enum class Level : uint8_t { Error, Warning };

struct Issue {
    Level level;
    std::string where;  // "Every mode, rule 3, action 2", "Motion rack", "config.json leds.groups"
    std::string msg;
};

// ---- Board configuration (config.json) ----

// Rotation from the sensor's axes to the prop's axes (x down the barrel, y to the left, z up): prop = m * sensor.
struct Mount {
    float m[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    void apply(const float in[3], float out[3]) const;
    bool is_identity() const;
};

struct LedGroup {
    std::string name;  // lower-case letters, digits and _
    std::string spec;  // "0-2", "3-9,12"
};

struct BoardConfig {
    // leds
    int led_count = 10;
    std::vector<LedGroup> groups;
    uint32_t max_ma = 400;           // battery ceiling (the firmware's own ceiling still applies)
    uint32_t usb_ma = 150;           // whenever USB is present (D7)
    uint16_t ma_per_channel = 20;
    uint16_t idle_ua_per_led = 1000;
    // imu
    Mount mount;
    bool mount_set = false;          // false: identity, and the page says the board is not calibrated
    float gyro_bias_dps[3] = {0, 0, 0};
    // sound
    float volume = 1.0f;             // 0..1, times the firmware's ceiling (audio::kVolumeCeiling)
};

// Reads the parts of config.json the engine uses. Other keys belong to other modules and are ignored.
void load_board_config(const Value& v, BoardConfig& out, std::vector<Issue>& issues);
// Writes the imu section in the format load_board_config reads.
Value mount_to_json(const Mount& m, const float gyro_bias_dps[3]);

// "+x", "-z" ... to a unit vector in sensor axes. False if not one of the six.
bool parse_axis_dir(const std::string& s, float out[3]);
// A mount from the sensor axes that point forward (down the barrel) and up, such as "+x" and "-z". They must be
// at right angles.
bool mount_from_axes(const std::string& forward, const std::string& up, Mount& out, std::string* err);

// LED lists: "all", "3", "0-2", "0-2,7", "muzzle", "muzzle,bar". Group names come from the board.
// Returns the LED indices in order, without repeats, below count. unknown gets the first name that is not a group
// (and the result then covers every LED).
std::vector<uint16_t> resolve_leds(const std::string& spec, const BoardConfig& board, std::string* unknown = nullptr);
// True if spec is well formed (names are not checked against a board).
bool leds_spec_ok(const std::string& spec);

// ---- Profile ----

struct Rgb {
    uint8_t r = 0, g = 0, b = 0;
};
// "#rrggbb" or "#rgb". False if not.
bool parse_color(const std::string& s, Rgb& out);

// Condition: "ammo > 0", "held_ms >= 800 and ammo >= 3", "pitch > 40 or roll > 60". "and" binds tighter.
enum class Var : uint8_t { Ammo, Capacity, HeldMs, Repeat, Pitch, Roll, Battery };
struct Vars {
    double v[7] = {};
    double& operator[](Var x) { return v[static_cast<int>(x)]; }
    double operator[](Var x) const { return v[static_cast<int>(x)]; }
};
enum class CmpOp : uint8_t { Eq, Ne, Gt, Lt, Ge, Le };
struct Term {
    Var var;
    CmpOp op;
    double value;
};
struct Condition {
    std::vector<std::vector<Term>> any;  // OR of ANDs; empty: always true
    bool parse(const std::string& src, std::string* err);
    bool eval(const Vars& v) const;
};

enum class Fx : uint8_t { Solid, Pulse, Chase, Sparkle, Flicker, Rainbow, Bar, Ramp, Flash, Fade, Muzzle, Sweep, Off };
struct FxInfo {
    Fx fx;
    const char* name;
    bool top;            // default layer
    uint32_t ms;         // default ms (0: none)
    uint32_t period_ms;  // default period
    const char* color;   // default colour
};
const FxInfo& fx_info(Fx f);
bool parse_fx(const std::string& s, Fx& out);

enum class BarSource : uint8_t { Ammo, Battery };

struct LightAction {
    Fx fx = Fx::Solid;
    bool top = false;
    Rgb color{255, 255, 255};
    Rgb color2{};
    bool has_color2 = false;
    std::string leds;  // as written; resolved against the board when it runs
    uint32_t ms = 0;
    uint32_t period_ms = 1000;
    BarSource value = BarSource::Ammo;
};

enum class ActionKind : uint8_t { Sound, Stop, Light, Ammo, Mode, Wait, Run, Power };
enum class ModeTo : uint8_t { Next, Prev, Index };

struct Action {
    ActionKind kind = ActionKind::Wait;
    // sound
    std::vector<std::string> files;  // one is picked at random
    float gain = 1.0f;
    bool loop = false;
    std::string channel;
    // stop: "all", a channel or a file
    std::string stop;
    // light
    LightAction light;
    // ammo
    bool refill = false;
    int delta = 0;
    // mode
    ModeTo mode_to = ModeTo::Next;
    int mode_index = -1;
    // wait
    uint32_t wait_ms = 0;
    // run
    int sequence = -1;
    int source_index = 0;  // index in the file's list, for messages
};

struct Repeat {
    int times = 1;           // 0 with while_held: until released
    uint32_t every_ms = 100;
    bool while_held = false;
};

struct Rule {
    std::string when;
    Condition cond;
    Repeat repeat;
    std::vector<Action> actions;
    int source_index = 0;  // index in the file's list, for logs (rules that could not be read are left out)
};

struct Mode {
    std::string name;
    double idle_after_s = 30;
    std::vector<Rule> rules;
};

enum class MotionType : uint8_t { Spike, Rack, Turn, Tilt, Shake };

struct MotionDef {
    std::string name;
    MotionType type = MotionType::Spike;
    int axis = 0;  // 0 x, 1 y, 2 z
    int sign = 0;  // +1, -1, or 0 for "either way" (turn) / unsigned (rack)
    float g = 2.0f;
    float dps = 300.0f;
    float deg = 45.0f;
    bool pitch = true;   // tilt: pitch or roll
    bool above = true;   // tilt: above or below
    uint32_t hold_ms = 300;
    uint32_t within_ms = 500;
    uint32_t min_ms = 50;
    uint32_t cooldown_ms = 300;
    int count = 3;
};

struct Timing {
    uint32_t hold_ms = 800;
    uint32_t double_ms = 300;
    uint32_t repeat_ms = 250;
};

struct Sequence {
    std::string name;
    std::vector<Action> actions;
};

struct Profile {
    std::string name, author, description;
    int capacity = 0;  // 0: ammo is not counted
    int low = 0;
    Timing timing;
    std::vector<MotionDef> motions;
    std::vector<Sequence> sequences;
    std::vector<Rule> rules;  // in every mode
    std::vector<Mode> modes;
};

// Reads a profile from JSON text (comments allowed). Returns false if the text is not JSON or not an object; the
// issue then says where. Otherwise returns true and lists every problem in issues.
bool load_profile(const std::string& text, Profile& out, std::vector<Issue>& issues);
bool load_profile(const Value& v, Profile& out, std::vector<Issue>& issues);

// Checks a profile against a board: LED group names and LED numbers past the end.
void check_profile_on_board(const Profile& p, const BoardConfig& board, std::vector<Issue>& issues);

// Every event a profile can name: trigger.* and mode.*, motion.<name> (and .end for tilts), power, time and ammo.
bool event_known(const Profile& p, const std::string& name);

// Issues as JSON: [{"level":"error","where":"...","msg":"..."}]
Value issues_to_json(const std::vector<Issue>& issues);
int count_errors(const std::vector<Issue>& issues);

}  // namespace engine

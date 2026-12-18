// Profiles (format 2, docs/blocks.md) and the parts of the board's config.json the engine uses: the data
// model, loading and checking.
//
// Loading never stops at the first problem: it reads everything it can, lists every problem as an Issue, and leaves
// out only the parts it cannot use (a start block with an unknown event, a block it cannot read). The page shows the
// issues as the user types; the board writes them to system/log.txt.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "engine/value.h"

namespace engine {

inline constexpr const char* kProfileFormat = "blaster-fx-profile/2";

// ---- Issues ----

enum class Level : uint8_t { Error, Warning };

struct Issue {
    Level level;
    std::string where;  // "Main, start 3", "Page Fire, block 2.1", "Motion rack", "config.json leds.groups"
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
    std::string led_type;            // the chip's own name (see led_type_canonical); "" = the firmware's default
    std::string led_order;           // colour order in capitals, such as "GRB"; "" = the chip's usual order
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

// config.json leds.type to the chip's own name, case ignored: a part number ("ws2812b", "APA102C", "sk6812w"...) or
// the wire count ("3-wire" is WS2812B, data only; "4-wire" is APA102, clock and data). "" if not a chip the config
// can choose. The names match the LED driver's (leds::parse_type).
std::string led_type_canonical(const std::string& s);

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

// ---- Expressions ----
//
// Written as lists in the file: [">", "ammo", 0], ["and", [">=", "trigger.held_ms", 800], [">=", "ammo", 3]].
// A value is a number, a variable or reading by name, or an operator with its arguments. True is not 0.
enum class Op : uint8_t {
    Num,
    Var,      // index: the variable
    VarMin,   // "ammo.min"
    VarMax,   // "ammo.max"
    Pitch,
    Roll,
    Battery,  // percent
    Usb,      // 1 or 0
    Down,     // index: the button; 1 or 0
    HeldMs,   // index: the button; how long it has been down, or how long the last press was
    PageMs,   // how long this page has run
    Add, Sub, Mul, Div, Mod, Min, Max, Random,
    Eq, Ne, Lt, Le, Gt, Ge,
    And, Or, Not,
};

struct Expr {
    Op op = Op::Num;
    int16_t index = 0;
    double num = 0;
    std::vector<Expr> args;
};

// Reads an expression. False (and err says why) if it cannot.
struct Profile;
bool parse_expr(const Value& v, const Profile& p, Expr& out, std::string* err);
// Writes it back as the file has it.
Value expr_to_json(const Expr& e, const Profile& p);

// ---- Light effects ----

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

struct LightAction {
    Fx fx = Fx::Solid;
    bool top = false;
    Rgb color{255, 255, 255};
    Rgb color2{};
    bool has_color2 = false;
    std::string leds;  // as written; resolved against the board when it runs
    uint32_t ms = 0;
    uint32_t period_ms = 1000;
    uint32_t for_ms = 0;  // the effect ends after this long (0: it stays, or ends by itself as top effects do)
    int16_t value = -1;   // bar: the variable it shows, or -1 for the battery
};

// ---- Events ----

enum class Ev : uint8_t {
    Press, Release, Click, Double, Held,  // arg: the button (0 trigger, 1 side)
    Motion, MotionEnd,                    // arg: the motion
    Idle, Boot, Shutdown, BatteryLow, UsbIn, UsbOut,
    Becomes,                              // the start block's condition turned true
};

struct EventRef {
    Ev ev = Ev::Boot;
    int16_t arg = 0;
    uint32_t ms = 0;  // held: how long; idle: the time with no input
};

// ---- Blocks ----

enum class BlockKind : uint8_t {
    Sound, Stop, Light, Wait, WaitFor, WaitUntil, Set, Change, If, Repeat, RepeatWhile, Together, Goto, Start, End, Power,
};

struct Block {
    BlockKind kind = BlockKind::Wait;
    uint16_t src = 0;  // its place in the file's list (blocks the loader could not read are left out), for paths
    // sound
    std::vector<std::string> files;  // one is picked at random
    float gain = 1.0f;
    bool loop = false;
    std::string channel;
    bool wait = false;  // wait until it is done
    // stop: "all", a channel or a file
    std::string stop;
    // light
    LightAction light;
    // wait: ms; set: to; change: by; if, wait_until, repeat_while: the condition; repeat: the count
    Expr value;
    // wait_for: the event; wait_for, wait_until: give up after ms (0: never)
    EventRef event;
    uint32_t ms = 0;
    // set, change
    int16_t var = -1;
    bool wrap = false;
    // if: then and else; repeat, repeat_while: the blocks repeated
    std::vector<Block> body, other;
    // together
    std::vector<std::vector<Block>> branches;
    bool any = false;  // until "any" (otherwise "all")
    // goto, start
    int16_t page = -1;
    bool restart = false;
};

// ---- The profile ----

struct VarDef {
    std::string name;
    int32_t init = 0;
    int32_t min = -1000000000;
    int32_t max = 1000000000;
    bool has_min = false, has_max = false;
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

// Button timing, for the input driver (ButtonFsm). A press longer than hold_ms is not a click.
struct Timing {
    uint32_t hold_ms = 800;
    uint32_t double_ms = 300;
    uint32_t repeat_ms = 250;
};

struct Start {
    EventRef event;
    bool has_cond = false;
    Expr cond;
    int16_t page = -1;
    bool restart = false;
    int index = 0;  // position in the file's list, for messages
};

struct Page {
    std::string name;
    bool state = true;  // "state" or "background"
    int priority = 1;   // 1..5
    std::vector<Block> blocks;
    std::vector<Block> stopped;  // run all at once when the page is interrupted
};

inline constexpr int kMaxNesting = 10;  // blocks inside blocks, deepest

struct Profile {
    std::string name, author, description;
    std::string buttons[2] = {"Trigger", "Side"};  // names for the editor; they change nothing
    Timing timing;
    std::vector<VarDef> vars;
    std::vector<MotionDef> motions;
    std::vector<Start> starts;
    int idle_page = -1;
    std::vector<Page> pages;

    int find_var(const std::string& name) const;
    int find_page(const std::string& name) const;
    int find_motion(const std::string& name) const;
};

// Reads a profile from JSON text (comments allowed). Returns false if the text is not JSON or not an object; the
// issue then says where. Otherwise returns true and lists every problem in issues.
bool load_profile(const std::string& text, Profile& out, std::vector<Issue>& issues);
bool load_profile(const Value& v, Profile& out, std::vector<Issue>& issues);

// Checks a profile against a board: LED group names and LED numbers past the end.
void check_profile_on_board(const Profile& p, const BoardConfig& board, std::vector<Issue>& issues);

// Event names: "trigger.press", "side.held", "motion.rack", "motion.aim_up.end", "idle", "boot" ...
// parse_event reads one; false if the profile has no such event. event_name writes one (without ms).
bool parse_event(const Profile& p, const std::string& name, EventRef& out);
std::string event_name(const Profile& p, const EventRef& e);

// Issues as JSON: [{"level":"error","where":"...","msg":"..."}]
Value issues_to_json(const std::vector<Issue>& issues);
int count_errors(const std::vector<Issue>& issues);

}  // namespace engine

// The behaviour engine: runs a profile's rules (docs/modes.md).
//
// Inputs: button events, motion samples, battery and USB, and time. Outputs, through a Sink: sounds to play and stop,
// "turn off now", and a log of each event with the rules it ran. The LED frame is drawn on request (render()).
//
// Time is milliseconds from any fixed start, given with every call. The engine never reads a clock, so it runs the
// same on the board, in the host tests and in the page, and tests can run hours of play in microseconds.
//
// Order of things:
//   - Every matching rule runs: the profile's own rules, then the active mode's.
//   - Events that actions cause (mode.enter, ammo.empty, ammo.low, ammo.full) run after the event that caused them
//     has finished, in order.
//   - wake runs just before the button or motion event that ended idle.
//   - A wait delays the rest of its list. A run starts a sequence alongside. A repeat runs its actions again every
//     every_ms; a mode change or turning off stops repeats, and turning off stops waits too.
//
// Plain C++17, no ESP-IDF. Not thread-safe: call it from one task.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "engine/buttons.h"
#include "engine/lights.h"
#include "engine/motion.h"
#include "engine/profile.h"

namespace engine {

enum class Button : uint8_t { Trigger, Mode };

struct SoundCmd {
    std::string file;  // picked from the action's list
    float gain = 1.0f;
    bool loop = false;
    std::string channel;  // empty: none. A sound on a channel replaces the one already on it
};

// Which rule ran: scope -1 is the profile's own rules, otherwise the mode's index. index is the rule's position in
// the file's list.
struct RuleRef {
    int scope;
    int index;
};

struct EventInfo {
    uint32_t held_ms = 0;
    uint16_t repeat = 0;
};

class Sink {
public:
    virtual ~Sink() = default;
    virtual void play(int64_t /*t*/, const SoundCmd&) {}
    // "all", a channel, or a file name (case is ignored)
    virtual void stop(int64_t /*t*/, const std::string& /*target*/) {}
    // The turn-off finished (1.5 s after shutdown): the board turns off now.
    virtual void power_off(int64_t /*t*/) {}
    // Every event while on, with the rules it ran (empty if none).
    virtual void event(int64_t /*t*/, const std::string& /*name*/, const EventInfo&, const std::vector<RuleRef>&) {}
    // A motion detector fired (also while off, for tuning). name is the motion's name, with ".end" for a tilt ending.
    virtual void motion(int64_t /*t*/, const std::string& /*name*/) {}
    // The profile's button timing, for the input driver.
    virtual void timing(const Timing&) {}
};

class Engine {
public:
    explicit Engine(Sink& sink);

    void set_board(const BoardConfig& board);
    const BoardConfig& board() const { return board_; }
    // Takes a loaded profile. Waits and repeats stop; if on, the mode and ammo are kept where they still fit.
    void set_profile(const Profile& p);
    const Profile& profile() const { return p_; }
    void set_seed(uint32_t seed) { rng_ = seed ? seed : 1; }

    // ---- Power ----
    void power_on(int64_t now);
    // Runs the shutdown rules; power_off() follows 1.5 s later.
    void request_off(int64_t now);
    bool on() const { return on_; }
    bool stopping() const { return stopping_; }
    bool idle() const { return idle_; }

    // ---- Inputs ----
    void button(Button b, ButtonEvent e, int64_t now, uint32_t held_ms = 0, uint16_t repeat = 0);
    // Raw sensor sample: acceleration in g and rate in deg/s, sensor axes. The mount and gyro bias are applied here.
    void motion_sample(int64_t now, const float a[3], const float g[3], float dt_s);
    void set_battery(float volts, int64_t now);
    void set_usb(bool present, int64_t now);
    // Makes mode i active, as a mode action would (mode.enter follows). For the web page's "try this mode".
    void select_mode(int i, int64_t now);
    // Runs everything due by now: waits, repeats, the turn-off, idle. Call often (each frame or every 10 ms).
    void advance(int64_t now);
    // When something is next due (for a sleeping task), or -1.
    int64_t next_due() const;

    // ---- Output ----
    // 3 bytes per LED, board().led_count LEDs, before brightness and the current limit.
    void render(int64_t now, uint8_t* rgb);

    // ---- State ----
    int mode() const { return mode_; }
    int ammo() const { return ammo_; }
    int capacity() const { return p_.capacity; }
    float battery() const { return battery_; }
    bool usb() const { return usb_; }
    float pitch() const { return att_.pitch(); }
    float roll() const { return att_.roll(); }
    const float* lin() const { return att_.lin(); }  // prop axes, g, gravity removed
    const float* gyr() const { return gyr_; }        // prop axes, deg/s, bias removed
    bool button_down(Button b) const { return down_[static_cast<int>(b)]; }

private:
    struct Timer {
        int64_t due;
        uint64_t order;
        enum class Kind : uint8_t { Actions, Repeat, Off } kind;
        // Actions: continue list from index
        const std::vector<Action>* list = nullptr;
        size_t index = 0;
        int depth = 0;
        // Repeat
        int scope = 0, rule = 0;
        int iter = 0;
        EventInfo info;
        uint32_t gen = 0, mode_gen = 0;
    };

    void dispatch(const std::string& name, int64_t t, const EventInfo& info = {});
    void queue_event(const std::string& name);
    void drain(int64_t t);
    bool run_rule(int scope, int rule_index, int iter, const EventInfo& info, int64_t t);
    void run_actions(const std::vector<Action>& list, size_t i, int depth, int64_t t);
    void do_action(const Action& a, int depth, int64_t t);
    void change_ammo(const Action& a);
    void set_mode(int i, int64_t t);
    void shutdown(int64_t t);
    void activity(int64_t t);
    void schedule(Timer tm);
    Vars vars(const EventInfo& info) const;
    const Rule* rule_at(int scope, int index) const;
    uint32_t rand();
    float ammo_frac() const;
    float battery_frac() const;

    Sink& sink_;
    BoardConfig board_;
    Profile p_;
    Lights lights_;
    Attitude att_;
    Detectors det_;
    float gyr_[3] = {};

    bool on_ = false, stopping_ = false, idle_ = false;
    int mode_ = 0;
    int ammo_ = 0;
    float battery_ = 3.9f;
    bool usb_ = false;
    bool down_[2] = {false, false};
    int64_t last_act_ = 0;
    uint32_t gen_ = 0, mode_gen_ = 0;
    uint64_t order_ = 0;
    uint32_t rng_ = 0x2545F491u;
    std::vector<Timer> timers_;
    std::vector<std::string> pending_;
    bool draining_ = false;
};

}  // namespace engine

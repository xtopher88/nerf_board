// The behaviour engine: runs a profile's pages of blocks (docs/blocks.md).
//
// Inputs: button events, motion samples, battery and USB, sounds that ended, and time. Outputs, through a Sink:
// sounds to play and stop, "turn off now", and a log of events and pages. The LED frame is drawn on request
// (render()).
//
// Time is milliseconds from any fixed start, given with every call. The engine never reads a clock, so it runs the
// same on the board, in the host tests and in the page, and tests can run hours of play in microseconds.
//
// How it runs:
//   - Each running page is a thread with its own place in its blocks. A together block adds a thread per branch.
//     There are at most kMaxThreads; a page or a together that would need more is not started (Sink::page NoRoom).
//   - One state page runs at a time; background pages run alongside. Starting a page follows the priorities in
//     docs/blocks.md "Interruption". An interrupted page's "stopped" blocks run at once, before the new page starts.
//   - A thread runs until a block waits (wait, wait for, wait until, a sound with wait, a together) or it ends. After
//     kBudget blocks without a wait it lets the others run and goes on 1 ms later, so a loop cannot hang the board.
//   - Within one event: threads waiting for it are woken, then the start blocks run in their order, then every
//     thread that is ready runs. Then "becomes" start blocks and wait-until conditions are checked, up to
//     kMaxChained rounds. If no state page is running, the Idle page starts.
//   - Waits and timers run at their due time, not when advance() notices them.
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

enum class Button : uint8_t { Trigger, Side };

struct SoundCmd {
    std::string file;  // picked from the block's list
    float gain = 1.0f;
    bool loop = false;
    std::string channel;  // empty: none. A sound on a channel replaces the one already on it
};

enum class PageEvent : uint8_t {
    Start,    // started
    End,      // came to its end, or ran an end block
    Stop,     // interrupted, or left by a goto
    Refused,  // a start that the priorities did not allow
    NoRoom,   // no free thread for it (or for a together's branches)
};
const char* name(PageEvent e);

class Sink {
public:
    virtual ~Sink() = default;
    // Returns an id for the sound (anything but 0), which the board reports through Engine::sound_done() when the
    // sound ends. 0: it is not playing, and a "wait until done" does not wait.
    virtual uint32_t play(int64_t /*t*/, const SoundCmd&) { return 0; }
    // "all", a channel, or a file name (case is ignored)
    virtual void stop(int64_t /*t*/, const std::string& /*target*/) {}
    // The turn-off finished (1.5 s after shutdown): the board turns off now.
    virtual void power_off(int64_t /*t*/) {}
    // Every event while on, with the pages its start blocks started (empty if none). name as in the file:
    // "trigger.press", "motion.rack", "becomes".
    virtual void event(int64_t /*t*/, const std::string& /*name*/, const std::vector<int>& /*started*/) {}
    // A page started, ended, was stopped, refused or found no room. page indexes Profile::pages.
    virtual void page(int64_t /*t*/, int /*page*/, PageEvent) {}
    // A motion detector fired (also while off, for tuning). name is the motion's name, with ".end" for a tilt ending.
    virtual void motion(int64_t /*t*/, const std::string& /*name*/) {}
    // The profile's button timing, for the input driver.
    virtual void timing(const Timing&) {}
    // A start block's event happened and its condition held: start indexes Profile::starts; started is false when
    // the priorities refused its page or there was no room. For the web page's trace.
    virtual void start(int64_t /*t*/, int /*start*/, bool /*started*/) {}
    // A variable changed: by a set or change block, or set_var(). Not for the values power_on() starts with.
    virtual void var(int64_t /*t*/, int /*var*/, int32_t /*value*/) {}
};

// Where a thread is, for the web page's trace (Engine::snapshot()).
//   path: the block it is at, as keys and indexes into the page in the file: "do.3", "do.2.then.0",
//   "do.1.do.4" (inside a repeat), "do.0.together.1.2" (branch 1 of a together). Indexes count from 0 and follow
//   the file, also when the loader left a block out.
struct ThreadView {
    int thread = 0;      // slot, 0 .. kMaxThreads-1
    int parent = -1;     // the thread whose together started it, or -1
    int page = -1;       // indexes Profile::pages
    std::string path;
    const char* wait = "ready";  // "ready", "time", "event", "until", "sound", "together"
    int64_t left_ms = -1;        // time: ms to go; event and until: ms before it gives up; else -1
    uint32_t sound = 0;          // sound: the id it waits for
    std::string event;           // event: the event's name
};

class Engine {
public:
    static constexpr int kMaxThreads = 8;
    static constexpr int kBudget = 256;      // blocks a thread runs before it lets the others run
    static constexpr int kMaxChained = 64;   // rounds of "becomes" and wait-until after one input
    static constexpr int kMaxSounds = 16;    // sounds followed for channels, loops and "wait until done"

    explicit Engine(Sink& sink);

    void set_board(const BoardConfig& board);
    const BoardConfig& board() const { return board_; }
    // Takes a loaded profile. Every page stops (without its stopped blocks); if on, variables with the same name keep
    // their value (within the new limits) and the Idle page starts on the next call.
    void set_profile(const Profile& p);
    const Profile& profile() const { return p_; }
    void set_seed(uint32_t seed) { rng_ = seed ? seed : 1; }

    // ---- Power ----
    // Variables start at their init, then the boot start blocks run; then the Idle page, if no state page started.
    void power_on(int64_t now);
    // Stops every page, runs the shutdown start blocks; power_off() follows 1.5 s later.
    void request_off(int64_t now);
    bool on() const { return on_; }
    bool stopping() const { return stopping_; }
    bool idle() const { return idle_; }  // an idle start's time has passed with no input

    // ---- Inputs ----
    // Button events from ButtonFsm. Hold and Repeat are ignored: held times come from the start blocks.
    void button(Button b, ButtonEvent e, int64_t now, uint32_t held_ms = 0, uint16_t repeat = 0);
    // Raw sensor sample: acceleration in g and rate in deg/s, sensor axes. The mount and gyro bias are applied here.
    void motion_sample(int64_t now, const float a[3], const float g[3], float dt_s);
    void set_battery(float volts, int64_t now);
    void set_usb(bool present, int64_t now);
    // A sound the Sink returned an id for has ended (played out, stopped or replaced). Unknown ids are ignored.
    void sound_done(uint32_t id, int64_t now);
    // Starts page i as a start block with "restart" would, but whatever the priority of the state page running: for
    // the web page's "try this page" (▶).
    void start_page(int i, int64_t now);
    // ---- Running parts of a profile by hand (the web page, the console) ----
    // An event by name, as if it happened: "trigger.press", "side.click", "trigger.held 1200", "motion.rack",
    // "idle", "usb.in". A press or release changes the button's state as a real one would. held and idle with no
    // time fire every time the start blocks use, shortest first. False, with why in err, for an event the profile
    // does not have, for shutdown (the turn-off block does that) and becomes (its condition does), or while off.
    bool inject(const std::string& name, int64_t now, std::string* err = nullptr);
    // The start block at place i in the file's main.starts (Start::index) alone, as if its event happened: its condition is checked and its page starts
    // by the usual priority rules (Sink::start says whether it did). False, with why in err, if there is no such start
    // block, its condition is false, the page was refused, or the engine is off.
    bool fire_start(int i, int64_t now, std::string* err = nullptr);
    // Sets a variable as a set block would, within its limits. False if there is no such variable.
    bool set_var(int i, int32_t value, int64_t now);
    // Stops a running page as an interruption does: its stopped blocks run. False if it is not running.
    bool halt_page(int page, int64_t now);
    // Every page stops (no stopped blocks), every sound stops and the lights clear. The Idle page then starts.
    void stop_all(int64_t now);
    // Every thread in use: the root of each page first, then branches.
    std::vector<ThreadView> snapshot(int64_t now) const;

    // Runs everything due by now. Call often (each frame or every 10 ms).
    void advance(int64_t now);
    // When something is next due (for a sleeping task), or -1.
    int64_t next_due() const;

    // ---- Output ----
    // 3 bytes per LED, board().led_count LEDs, before brightness and the current limit.
    void render(int64_t now, uint8_t* rgb);

    // ---- State ----
    int var(int i) const { return i >= 0 && i < static_cast<int>(vars_.size()) ? vars_[static_cast<size_t>(i)] : 0; }
    int state_page() const { return state_page_; }  // -1: none
    std::vector<int> running() const;               // the pages with a thread, state page first
    int threads() const;                            // threads in use
    float battery() const { return battery_; }
    int battery_percent() const;
    bool usb() const { return usb_; }
    float pitch() const { return att_.pitch(); }
    float roll() const { return att_.roll(); }
    const float* lin() const { return att_.lin(); }  // prop axes, g, gravity removed
    const float* gyr() const { return gyr_; }        // prop axes, deg/s, bias removed
    bool button_down(Button b) const { return down_[static_cast<int>(b)]; }

private:
    enum class Wait : uint8_t { Ready, Time, Event, Cond, Sound, Children };

    struct Frame {
        const Block* owner;  // the repeat that runs this list, or nullptr
        const std::vector<Block>* list;
        uint32_t pc;
        int32_t left;  // repeat: times still to run, this one included
    };

    struct Thread {
        bool used = false;
        uint32_t gen = 0;  // changes each time the slot is used
        int16_t page = -1;
        int8_t parent = -1;  // -1: the page itself; else the thread whose together started this branch
        int64_t t0 = 0;      // when its page started
        Frame stack[kMaxNesting + 1];
        int depth = 0;
        Wait wait = Wait::Ready;
        int64_t due = -1;  // Time: when; Event, Cond, Sound: give up then; -1: never
        int64_t poll = -1;  // Cond: when to check the condition again (conditions such as page_ms change with time)
        uint64_t order = 0;
        const Block* block = nullptr;  // the block it waits in
        uint32_t sound = 0;
        int children = 0;
        bool any = false;
    };

    struct Ctx {
        int64_t now;
        int64_t t0;
    };

    struct ActiveSound {
        uint32_t id;
        bool loop;
        std::string file, channel;
    };

    // Pages and threads
    int new_thread(int page, int parent, const std::vector<Block>& list, int64_t t0);
    void kill(int ti);
    void kill_all();
    int root_of(int ti) const;
    int thread_of_page(int page) const;
    bool begin_page(int page, bool restart, int64_t t, bool force = false);
    void stop_page(int page, int ti, int64_t t);
    void end_root(int root, int64_t t, PageEvent why);
    void finish(int ti, int64_t t);
    void ready(int ti);
    void pump(int64_t t);
    void run_thread(int ti, int64_t t);
    void run_instant(const std::vector<Block>& list, const Ctx& c, int& budget);
    void settle(int64_t t);

    // Events
    void fire(const EventRef& e, int64_t t);
    void activity(int64_t t);
    void shutdown(int64_t t);
    void power_down(int64_t t);
    std::string path_of(int ti) const;

    // Blocks
    double eval(const Expr& e, const Ctx& c);
    void assign(const Block& b, const Ctx& c);
    uint32_t play(const Block& b, int64_t t);
    void stop_sounds(const std::string& target, int64_t t);
    void release_sound(size_t i);
    void reset_vars();
    void prepare();  // per-profile lists: held times, idle times, "becomes" state
    uint32_t rand();
    float battery_frac() const;

    Sink& sink_;
    BoardConfig board_;
    Profile p_;
    Lights lights_;
    Attitude att_;
    Detectors det_;
    float gyr_[3] = {};

    bool on_ = false, stopping_ = false, idle_ = false;
    bool settling_ = false, pumping_ = false, off_pending_ = false;
    int64_t off_at_ = -1;
    float battery_ = 3.9f;
    bool usb_ = false;
    bool down_[2] = {false, false};
    int64_t press_t_[2] = {0, 0};
    uint32_t last_held_[2] = {0, 0};
    size_t held_next_[2] = {0, 0};
    std::vector<uint32_t> held_ms_[2];  // the held times the start blocks use, per button, shortest first
    std::vector<uint32_t> idle_ms_;     // the idle times, shortest first
    size_t idle_next_ = 0;
    int64_t last_act_ = 0;
    uint64_t order_ = 0;
    uint32_t rng_ = 0x2545F491u;

    Thread threads_[kMaxThreads];
    int state_page_ = -1;    // the state: its page keeps the state after the Idle page's blocks end
    int state_thread_ = -1;  // its thread, or -1 once its blocks have ended
    std::vector<int32_t> vars_;
    std::vector<float> fracs_;
    std::vector<uint8_t> becomes_;  // per start block: its condition's last value
    std::vector<ActiveSound> sounds_;
};

}  // namespace engine

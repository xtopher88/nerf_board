// Button events from debounced presses and releases: press, release, click, double, hold and repeat.
//
// The same order as the firmware's inputs component (inputs.h):
//   Press ... Release, then Click once the double-click window has passed with no second press
//   Press ... Release, Press ... Release -> Double (on the second release; no Click)
//   Press ... Hold (after hold_ms), Repeat every repeat_ms while held ... Release (no Click)
// A button already down when the board starts (the trigger pull that turned it on) gives no events until released.
//
// Plain C++17, no ESP-IDF. The page uses it for the keyboard and mouse.
#pragma once

#include <cstdint>
#include <functional>

#include "engine/profile.h"

namespace engine {

enum class ButtonEvent : uint8_t { Press, Release, Click, Double, Hold, Repeat };
const char* name(ButtonEvent e);

class ButtonFsm {
public:
    // event, time, held_ms (release, click, double, hold, repeat), repeat count (repeat)
    using Emit = std::function<void(ButtonEvent, int64_t t, uint32_t held_ms, uint16_t repeat)>;

    void set_timing(const Timing& t) { timing_ = t; }
    // Down at start-up: no events until it is released.
    void begin_held(int64_t t);
    // A debounced change.
    void set(bool down, int64_t t, const Emit& emit);
    // Call often (every few ms): hold, repeat and click come from here.
    void tick(int64_t t, const Emit& emit);
    // When the next timed event is due, or -1 if none.
    int64_t next_due() const;
    bool down() const { return down_; }
    void reset();

private:
    Timing timing_;
    bool down_ = false;
    bool down_at_start_ = false;
    int64_t down_at_ = 0;
    bool held_ = false;
    int64_t next_repeat_ = 0;
    uint16_t repeats_ = 0;
    bool click_pending_ = false;
    int64_t released_at_ = 0;
    uint32_t last_held_ = 0;
    bool second_ = false;
};

}  // namespace engine

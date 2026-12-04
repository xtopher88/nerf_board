// Trigger (TRIG_SENSE, GPIO21), mode (MODE, GPIO40) and BOOT (GPIO0) buttons: debouncing and events.
//
// A task on core 1 samples the three pins every 2 ms. A level must be steady for the debounce time before it counts.
// Events for one button come in this order:
//   Press ... Release, then Click once the double-click window has passed with no second press
//   Press ... Release, Press ... Release -> Double (on the second release; no Click)
//   Press ... Hold (after hold_ms), Repeat every repeat_ms while held ... Release (no Click)
// Press and Release are immediate: use Press for firing. Click waits for the double-click window.
//
// BOOT is a strapping pin. After start-up it is an ordinary service button.
#pragma once

#include <cstdint>

#include "esp_err.h"

namespace inputs {

// Bring the module up and register its hardware test commands and status. Returns an error if the hardware is
// missing or broken; the rest of the firmware still starts.
esp_err_t init();

enum class Button : uint8_t { Trigger, Mode, Boot };
inline constexpr int kButtonCount = 3;

enum class EventType : uint8_t { Press, Release, Click, Double, Hold, Repeat };
inline constexpr int kEventTypeCount = 6;

struct Event {
    Button button;
    EventType type;
    uint16_t repeat;   // Repeat: 1, 2, 3 ... Otherwise 0
    uint32_t held_ms;  // Release, Hold, Repeat: how long the button has been down. Otherwise 0
    uint32_t time_ms;  // when it happened, ms since start-up
};

// Called from the input task for every event. Must be quick (set a flag, post to a queue) and must not block.
using Listener = void (*)(const Event& e);
// Up to 8 listeners. Returns false if the table is full. Thread-safe; normally called from a module's init().
bool add_listener(Listener fn);

// Debounced state now. False before init().
bool pressed(Button b);

struct Timing {
    uint16_t debounce_ms = 10;
    uint16_t double_ms = 300;  // gap allowed between a release and the second press of a double
    uint16_t hold_ms = 800;
    uint16_t repeat_ms = 250;
};
// Change the timing (e.g. from a profile). Values are clamped to sane ranges. Thread-safe.
void set_timing(const Timing& t);
Timing timing();

const char* name(Button b);
const char* name(EventType t);

}  // namespace inputs

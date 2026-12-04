// Red status LED on STATUS_LED (GPIO38, high lights it): steady on or off, blink codes and simple patterns.
//
// Patterns run in the background on an esp_timer; every call is thread-safe and returns at once. The last call wins.
// On the DevKitC-1 v1.1 GPIO38 is the on-board RGB LED's data line, so that LED flickers instead.
#pragma once

#include <cstdint>

#include "esp_err.h"

namespace status_led {

// Bring the module up and register its hardware test commands and status. Safe to call more than once (power
// calls it early when it needs the LED before main does).
esp_err_t init();

// Steady on or off. Stops any pattern.
void set(bool on);

// Blink code: n short flashes (200 ms on, 200 ms off), then 1 s off. Repeats until changed, or runs once and
// leaves the LED off. n is 1..9.
void blink_code(uint8_t n, bool repeat = true);

enum class Pattern : uint8_t {
    Off,
    On,
    Slow,  // 1 s on, 1 s off: charging
    Fast,  // 100 ms on, 100 ms off: attention, charger fault
};
void pattern(Pattern p);

// True while a run-once blink code is still running.
bool busy();

// Codes with a fixed meaning (components/power/README.md).
namespace code {
inline constexpr uint8_t kBatteryLow = 2;       // battery below the turn-off voltage: turning off
inline constexpr uint8_t kBatteryCritical = 3;  // battery below the critical voltage under load: turning off
inline constexpr uint8_t kLatchFault = 4;       // the power latch could not be confirmed
}  // namespace code

}  // namespace status_led

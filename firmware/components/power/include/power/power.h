// Power: the latch (PWR_HOLD), the reset-reason rules, the turn-off order, battery voltage, charger and USB power.
//
// The bootloader hook (bootloader_components/power_latch) has already set PWR_HOLD by the time init() runs.
// init() confirms it, and on the real board it does not return when the board must stay off (the hook let go of
// PWR_HOLD, the board was turned off while on USB, or the battery is below the turn-off voltage): it keeps every
// load off until the power goes, or a fresh trigger press turns the board back on. See components/power/README.md.
#pragma once

#include <cstdint>

#include "esp_err.h"

namespace power {

// Bring the module up and register its hardware test commands and status. Call first, before any load is turned
// on. Returns an error if the battery ADC cannot start; the rest of the firmware still starts.
esp_err_t init();

// ---- Turning off ----

enum class OffReason : uint8_t {
    ModeButton,       // the mode button held
    Idle,             // no input and no motion for the idle time
    LowBattery,       // resting voltage below the turn-off voltage
    CriticalBattery,  // below the critical voltage, even under load
    Remote,           // a request from the web page or the config protocol
    Test,             // pwr.off
    Profile,          // the profile's "turn off" block, after its shutdown blocks (main/player.cpp)
};
const char* to_string(OffReason r);

// Ordered turn-off (firmware-plan.md section 9): shutdown hooks (sound, then LEDs, then files, then the rest), wait
// for the trigger to be released, set the "shutting down" flag, drop PWR_HOLD, keep every load off, never restart.
// On USB the board cannot turn off: it stays in this off state (standby), showing the charge state on the status LED,
// until USB is removed (the power goes) or a fresh trigger press turns it back on (a restart).
// Never returns. Safe to call from any task; a second call blocks its caller.
[[noreturn]] void shutdown(OffReason reason);

// Stages run in this order; hooks within a stage run in the order they were added.
enum class HookStage : uint8_t { Sound, Lights, Files, Other };
// A shutdown hook turns its module's outputs off. It runs in the task that called shutdown(), may take a little
// time (a fade, up to about 1 s), and must not call shutdown(). Up to 12 hooks. Call from a module's init().
using ShutdownHook = void (*)();
bool add_shutdown_hook(ShutdownHook fn, HookStage stage = HookStage::Other);

// ---- USB power and the charger ----

// Debounced USB power (USB_PGOOD low). Read once for the current value; listeners report changes.
bool usb_present();
// Called from the power task when usb_present() changes (e.g. to change the LED current ceiling, D7). Must be
// quick and must not block. Up to 8.
using UsbListener = void (*)(bool present);
bool add_usb_listener(UsbListener fn);

enum class Charge : uint8_t {
    NoUsb,     // USB not present
    Charging,  // CHG_STAT low
    Charged,   // USB present, CHG_STAT high: full, or no battery
    Fault,     // CHG_STAT blinking (charger fault or timer)
};
Charge charge_state();
const char* to_string(Charge c);

// ---- Battery ----

enum class Battery : uint8_t { Unknown, Ok, Warn, Low, Critical };
const char* to_string(Battery b);

// Last battery reading in mV (0 if none yet), and its level against the thresholds. Cached: does not read the ADC.
int battery_mv();
Battery battery_level();
// Called from the power task when battery_level() changes. Must be quick. Up to 4.
using BatteryListener = void (*)(Battery level, int mv);
bool add_battery_listener(BatteryListener fn);

// A load probe returns true while its module draws real current (sound playing, LEDs lit). The low-battery monitor
// compares resting thresholds only when every probe says idle; under load it uses only the critical one. Up to 4.
using LoadProbe = bool (*)();
bool add_load_probe(LoadProbe fn);

// Profiles may make the thresholds stricter, never looser: values below board.h's are raised to them. mV.
void raise_thresholds(int warn_mv, int off_mv, int critical_mv);

}  // namespace power

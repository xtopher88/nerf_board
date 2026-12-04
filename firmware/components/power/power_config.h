// Power module design constants. Firmware choices, not board facts (those are in board/board.h).
#pragma once

#include <cstdint>

namespace power::cfg {

// USB_PGOOD and CHG_STAT polling.
inline constexpr uint32_t kPollMs = 20;
inline constexpr int kUsbDebounceSamples = 3;  // 60 ms steady before a USB change counts
// CHG_STAT changing this often means the charger is blinking it (fault or safety timer).
inline constexpr uint32_t kChgWindowMs = 2000;
inline constexpr int kChgFaultToggles = 4;

// Battery reading.
inline constexpr int kBatSamples = 32;            // ADC samples averaged per reading
inline constexpr uint32_t kBatPeriodMs = 10000;   // monitor reading interval
inline constexpr uint32_t kBatFirstMs = 2000;     // first monitor reading after start-up
inline constexpr uint32_t kBatQuietRetryMs = 1000;
inline constexpr uint32_t kBatQuietMaxWaitMs = 60000;  // after this, read under load (critical threshold only)
inline constexpr int kBatConfirm = 3;             // consecutive readings below a threshold before acting
inline constexpr uint32_t kBatCritConfirmGapMs = 200;
inline constexpr int kBatHysteresisMv = 100;      // back to Ok only above warn + this
// Plausible for a 1S LiPo, for bat.read's pass/fail.
inline constexpr int kBatPlausibleMinMv = 2500;
inline constexpr int kBatPlausibleMaxMv = 4400;
// Running on battery alone below this is impossible: the reading is wrong, so never turn off on it.
inline constexpr int kBatSensorFaultMv = 2000;

// Turning off.
inline constexpr uint32_t kTrigReleaseStableMs = 50;
inline constexpr uint32_t kCriticalReleaseTimeoutMs = 5000;  // critical battery: drop PWR_HOLD even if still pressed

// In the off state, a fresh trigger press (released for kWakeReleasedMs, then pressed for kWakePressedMs) clears
// the flag and restarts, turning the board back on. The trigger itself powers the board while pressed.
inline constexpr bool kWakeOnTrigger = true;
inline constexpr uint32_t kWakeReleasedMs = 200;
inline constexpr uint32_t kWakePressedMs = 50;

// The hook's record must be younger than this when init() reads it, or it is from an earlier boot.
inline constexpr uint32_t kHookFreshMs = 10000;

// Table sizes.
inline constexpr int kMaxShutdownHooks = 12;
inline constexpr int kMaxUsbListeners = 8;
inline constexpr int kMaxBatteryListeners = 4;
inline constexpr int kMaxLoadProbes = 4;

// Power task: core 0, low priority (USB and charger polling, battery monitor). Shutdown hooks may run on its stack.
inline constexpr uint32_t kTaskStack = 6144;
inline constexpr uint32_t kTaskPriority = 3;
inline constexpr int kTaskCore = 0;

}  // namespace power::cfg

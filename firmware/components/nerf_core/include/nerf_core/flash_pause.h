// Pausing sound and LED output while the flash is written.
//
// While the ESP32-S3 erases or writes flash, code and data read through the cache (PSRAM included) stall, which can
// glitch sound and LED timing. The owner agreed (2026-12-03) that sound and LEDs may pause while the flash is being
// updated, so writers announce it here and the output drivers pause cleanly (mute the amplifier, hold the last LED
// frame) instead of glitching.
//
// Writers:  { flash_pause::Scope s; write the file / OTA chunk; }   or   flash_pause::ping() for USB drive writes
// Outputs:  flash_pause::add_hook(fn) in init(); fn(true) on pause, fn(false) on resume.
#pragma once

#include <cstdint>

namespace flash_pause {

// Called on each change. Must be quick: set a flag, mute, return. Runs in the writer's task or the esp_timer task.
using Hook = void (*)(bool paused);
void add_hook(Hook hook);

// True while any writer holds a Scope or a ping is pending.
bool paused();

// Pause for the lifetime of the scope. Nests.
class Scope {
public:
    Scope();
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
};

// Pause now and resume hold_ms after the last ping. For writes that arrive in bursts, like a PC copying to the drive.
void ping(uint32_t hold_ms = 500);

}  // namespace flash_pause

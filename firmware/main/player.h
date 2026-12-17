// The behaviour engine on the board (components/engine/README.md, "Using it on the board"): the active profile runs
// on the real buttons, motion sensor, sounds and LEDs.
//
//   - Loads config.json and the active profile (profiles/<name>/profile.json, from config.json's "profile"), and
//     writes every problem to system/log.txt and the "engine" status.
//   - Loads the profile's sounds into PSRAM, so a trigger press never waits for the drive. A sound that does not fit
//     is loaded when it plays, in a task of its own.
//   - The engine task: button edges -> ButtonFsm -> Engine::button (the pull that turned the board on is not a press),
//     every motion sample, sounds that ended, battery and USB; the LED frame to the LED driver, which applies the
//     brightness and the current limit; the profile's "turn off" through power::shutdown().
//   - Reloads when the web page saves the active profile, config.json or one of its sounds (link file listener), when
//     the PC gives the drive back, and with eng.reload. Variables, mode and ammo are kept where they still fit.
//   - Console: eng.status, eng.run, eng.stop, eng.event, eng.set, eng.reload. Link: engine.*, trace.stream and
//     power.off (the pages' "Turn off": the profile's shutdown blocks, then power::shutdown, reason Remote).
#pragma once

#include "esp_err.h"

namespace player {

// Registers the commands, the status and the link requests; loads config.json, the profile and its sounds. Call after
// settings::init() and before usbdev::init(), so the files are read before the PC can take the drive.
esp_err_t init();

// Starts the engine task and turns the engine on (the boot start blocks run). Call after the drivers are up.
void start();

// Shutdown hook (first, in the Sound stage): the engine stops sending sounds and LED frames.
void off();

// The link's file listener: a saved or deleted file. Reloads (shortly after, in a task) if the engine uses it.
void on_file_changed(const char* path);

}  // namespace player

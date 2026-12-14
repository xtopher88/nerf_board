// The user's settings from config.json that the drivers use now. Today that is the sound volume; the LED and motion
// settings follow when the engine is connected to the drivers.
//
// config.json is read with the engine's own loader (the same checks the web page shows):
//   - at start-up, before the PC can take the drive,
//   - when the PC is done with the drive (storage reload hook),
//   - when the web page writes or deletes config.json over Bluetooth (link file listener),
//   - with the console command cfg.reload.
// A missing or unreadable file, or a missing setting, gives the default (volume 1.0 x the firmware's ceiling).
#pragma once

#include "esp_err.h"

namespace settings {

// Register cfg.reload and the "config" status, read config.json and apply it. Call after storage::init() and before
// usbdev::init(). Never fails the start-up: a bad file is reported in the status.
esp_err_t init();

// Read config.json again and apply it. reason goes to the log and the status ("boot", "usb", "link", "command").
void reload(const char* reason);

// For the storage reload hook and the link's file listener.
void on_drive_back(const char* reason);
void on_file_changed(const char* path);

}  // namespace settings

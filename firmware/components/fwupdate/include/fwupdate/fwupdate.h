// Firmware update by file (firmware-plan.md section 4): copy firmware.bin into system/ on the USB drive.
//
// The file is checked (image header, chip, project name, size against the free app slot), written to the other OTA
// slot while sound and LEDs pause, verified by ESP-IDF, deleted, logged to system/log.txt, and the board restarts
// into it. The new firmware runs "on probation" until confirm_running(); if it resets first, the bootloader goes
// back to the old one (CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE).
#pragma once

#include "esp_err.h"

namespace fwupdate {

// Register fw.info, fw.update and the "fw" status; install system/firmware.bin now if it is there (restarts), and
// check again each time the PC gives the drive back. Needs storage::init() first. Safe to call twice.
esp_err_t init();

// Call once start-up has finished. If this firmware is new and on probation, it is marked good when every health
// check passes; otherwise the board goes back to the previous firmware and restarts. Does nothing otherwise.
void confirm_running();

// A check confirm_running() runs before accepting new firmware, e.g. "the USB drive works". Must stay valid.
void add_health_check(const char* name, bool (*ok)());

}  // namespace fwupdate

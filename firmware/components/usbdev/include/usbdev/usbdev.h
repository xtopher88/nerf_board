// The USB port: the USB drive (MSC) and the USB serial test console (CDC) through TinyUSB, the reboot into the ROM
// bootloader for esptool, and (CONFIG_NERF_USB_MODE_JTAG) a development mode that leaves the port to the chip's
// USB-Serial/JTAG. See components/usbdev/README.md.
#pragma once

#include "esp_err.h"

namespace usbdev {

// Start USB and register the usb.* test commands and the "usb" status. Also starts fwupdate (fwupdate::init()),
// which installs system/firmware.bin first if it is on the drive. Call after storage::init().
esp_err_t init();

// True while a PC has the board set up as a USB device (TinyUSB "mounted"). Always false in development mode.
bool host_connected();

// Restart into the ROM bootloader (download mode). It appears on USB as the chip's USB-Serial/JTAG
// ("USB JTAG/serial debug unit", 303A:1001), a different serial port from the console's. Does not return.
[[noreturn]] void restart_to_bootloader(const char* why);

}  // namespace usbdev

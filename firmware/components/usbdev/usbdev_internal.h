// Shared between the usbdev source files. Not a public interface.
#pragma once

#include <cstddef>
#include <cstdint>

#include "esp_err.h"
#include "sdkconfig.h"
#include "storage/storage.h"

namespace usbdev::detail {

// ---- console.cpp: the line console on the USB serial port ----
struct ConsoleIo {
    int (*read)(uint8_t* buf, size_t n, uint32_t timeout_ms);  // bytes read; 0 on timeout
    void (*write)(const char* data, size_t n);                    // drops data while nobody listens
    bool (*connected)();                                          // a terminal has the port open
};
esp_err_t start_console(const ConsoleIo& io);

// ---- usbdev.cpp: the usbdev task, which owns every drive hand-over ----
enum class Event : uint8_t { Attached, Detached, Eject, DriveToPc, DriveToApp, RomBoot };
void post(Event e, const char* why = nullptr);  // any task, including TinyUSB's; never blocks

#if CONFIG_NERF_USB_MODE_TINYUSB
// ---- tusb.cpp: TinyUSB, the drive's SCSI side and the serial port ----
esp_err_t tusb_start();
bool tusb_running();
bool host_mounted();
bool host_suspended();
bool serial_open();   // DTR set by a terminal
bool vbus_present();  // USB_PGOOD says USB power; true when not sensed
void disconnect();    // drop off the bus (tud_disconnect)
void on_owner(storage::Owner now);  // storage's owner listener

struct DriveStats {
    uint32_t bytes_since_give;  // written by the PC since it got the drive
    int64_t last_write_us;      // esp_timer time of its last write, 0 if none
    bool dirty;                 // written beyond the start-up grace: reload after the idle time
};
DriveStats drive_stats();
#else
// ---- usj.cpp: development mode ----
esp_err_t usj_start();
#endif

}  // namespace usbdev::detail

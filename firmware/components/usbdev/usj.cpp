// Development mode (CONFIG_NERF_USB_MODE_JTAG): the USB port stays with the chip's USB-Serial/JTAG, so idf.py flash,
// idf.py monitor and JTAG debugging work as usual. The test console runs on that port too. There is no USB drive.
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_check.h"
#include "freertos/FreeRTOS.h"
#include "usbdev_internal.h"

namespace usbdev::detail {
namespace {

const char* TAG = "usbdev";

int usj_read(uint8_t* buf, size_t n, uint32_t timeout_ms) {
    return usb_serial_jtag_read_bytes(buf, n, pdMS_TO_TICKS(timeout_ms));
}

void usj_write(const char* data, size_t n) {
    if (usb_serial_jtag_is_connected()) usb_serial_jtag_write_bytes(data, n, pdMS_TO_TICKS(200));
}

bool usj_connected() { return usb_serial_jtag_is_connected(); }

}  // namespace

esp_err_t usj_start() {
    usb_serial_jtag_driver_config_t cfg = {};
    cfg.tx_buffer_size = 1024;
    cfg.rx_buffer_size = 512;
    ESP_RETURN_ON_ERROR(usb_serial_jtag_driver_install(&cfg), TAG, "usb_serial_jtag_driver_install");
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG_ENABLED
    usb_serial_jtag_vfs_use_driver();  // the log (secondary console) and this console share the driver
#endif
    return start_console({usj_read, usj_write, usj_connected});
}

}  // namespace usbdev::detail

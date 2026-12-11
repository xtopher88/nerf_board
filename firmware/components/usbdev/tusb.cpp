// TinyUSB (esp_tinyusb 2.x): the USB drive's SCSI side, the serial port, and USB power sensing.
//
// The drive: esp_tinyusb's own MSC storage layer mounts and unmounts the FAT volume itself and moves the volume to
// the PC on every USB attach. The firmware needs its own rules (storage.h, README.md), so no esp_tinyusb storage
// object is created. Instead the TinyUSB MSC callbacks that esp_tinyusb defines are replaced at link time
// (-Wl,--wrap, see CMakeLists.txt) by the __wrap_ functions below, which go through storage::host. Eject is seen
// through tud_msc_scsi_complete_cb (see there).
#include <atomic>
#include <cstring>

#include "board/board.h"
#include "board/pins.h"
#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_private/usb_phy.h"
#include "esp_rom_gpio.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "soc/gpio_sig_map.h"
#include "soc/system_reg.h"
#include "tinyusb.h"
#include "tinyusb_cdc_acm.h"
#include "usbdev_internal.h"

static_assert(CONFIG_TINYUSB_MSC_BUFSIZE % CONFIG_WL_SECTOR_SIZE == 0,
              "the MSC buffer must hold whole drive sectors (config/usb.defaults)");

namespace usbdev::detail {
namespace {

const char* TAG = "usbdev";

// Writes in the first seconds after the PC gets the drive are usually its own housekeeping (Windows writes
// "System Volume Information"). They alone do not start a reload, or every hand-back would cause another one.
constexpr int64_t kGraceUs = 3000 * 1000;
constexpr uint32_t kGraceBytes = 32 * 1024;
// esptool's reset: the (DTR 0, RTS 1) state must have started this recently.
constexpr int64_t kResetWindowUs = 1000 * 1000;

usb_phy_handle_t g_phy = nullptr;
std::atomic<bool> g_running{false};
StreamBufferHandle_t g_rx = nullptr;
std::atomic<uint32_t> g_bitrate{115200};

portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;
// Drive state, under g_mux
int64_t g_give_us = 0;
int64_t g_last_write_us = 0;
uint32_t g_bytes_since_give = 0;
uint32_t g_grace_bytes = 0;
bool g_dirty = false;
bool g_attention = false;  // report "medium may have changed" on the next TEST UNIT READY

// Serial line states, TinyUSB task only
struct LineState {
    bool dtr, rts;
    int64_t since_us;
};
LineState g_ls[3] = {};  // [0] now, [1] before, [2] before that
bool g_dtr = false;

// ---- PHY ----

esp_err_t setup_phy() {
    usb_phy_config_t conf = {};
    conf.controller = USB_PHY_CTRL_OTG;
    conf.target = USB_PHY_TARGET_INT;
    conf.otg_mode = USB_OTG_MODE_DEVICE;
    conf.otg_speed = USB_PHY_SPEED_FULL;
#if CONFIG_NERF_USB_VBUS_SENSE
    // Self-powered device: the controller watches "B-session valid" on a GPIO, so it sees the cable go even when
    // the battery keeps the board running.
    usb_phy_otg_io_conf_t io = {};
    io.iddig_io_num = io.avalid_io_num = io.vbusvalid_io_num = io.idpullup_io_num = -1;
    io.dppulldown_io_num = io.dmpulldown_io_num = io.drvvbus_io_num = -1;
    io.sessend_io_num = io.chrgvbus_io_num = io.dischrgvbus_io_num = -1;
    io.bvalid_io_num = NERF_PIN_USB_PGOOD;
    conf.otg_io_conf = &io;
#endif
    ESP_RETURN_ON_ERROR(usb_new_phy(&conf, &g_phy), TAG, "usb_new_phy");
#if CONFIG_NERF_USB_VBUS_SENSE
    // USB_PGOOD is low when USB power is present; the controller wants high. Invert it in the GPIO matrix,
    // before TinyUSB starts.
    esp_rom_gpio_connect_in_signal(NERF_PIN_USB_PGOOD, USB_SRP_BVALID_IN_IDX, true);
#if NERF_IS_DEVKIT
    gpio_pullup_en(pins::USB_PGOOD);  // open = no USB; tie to GND for "USB present"
#endif
#endif
    return ESP_OK;
}

// ---- events ----

void on_usb_event(tinyusb_event_t* event, void*) {
    switch (event->id) {
        case TINYUSB_EVENT_ATTACHED: post(Event::Attached); break;
        case TINYUSB_EVENT_DETACHED: post(Event::Detached); break;
        default: break;
    }
}

// ---- serial port ----

void cdc_rx(int itf, cdcacm_event_t*) {
    static uint8_t buf[CONFIG_TINYUSB_CDC_RX_BUFSIZE];  // TinyUSB task only
    size_t n = 0;
    if (tinyusb_cdcacm_read(static_cast<tinyusb_cdcacm_itf_t>(itf), buf, sizeof buf, &n) == ESP_OK && n > 0)
        xStreamBufferSend(g_rx, buf, n, 0);  // a full buffer drops input: nobody is reading it
}

void cdc_line_coding(int, cdcacm_event_t* event) {
    g_bitrate = event->line_coding_changed_data.p_line_coding->bit_rate;
}

void cdc_line_state(int, cdcacm_event_t* event) {
    const bool dtr = event->line_state_changed_data.dtr;
    const bool rts = event->line_state_changed_data.rts;
    const int64_t now = esp_timer_get_time();
    const bool dtr_fell = g_dtr && !dtr;
    g_dtr = dtr;
#if CONFIG_NERF_USB_1200_TOUCH
    // The Arduino convention: open the port at 1200 baud and close it.
    if (dtr_fell && g_bitrate == 1200) {
        post(Event::RomBoot, "1200-baud touch");
        return;
    }
#else
    (void)dtr_fell;
#endif
#if CONFIG_NERF_USB_ESPTOOL_RESET
    if (dtr == g_ls[0].dtr && rts == g_ls[0].rts) return;  // repeated state
    g_ls[2] = g_ls[1];
    g_ls[1] = g_ls[0];
    g_ls[0] = {dtr, rts, now};
    // esptool's classic reset: (DTR 0, RTS 1) holds EN low; then (DTR 1, RTS 1) and (DTR 1, RTS 0) release EN with
    // IO0 low. The Unix variant goes straight from (0, 1) to (1, 0). Flow control alone never shows (0, 1) first.
    auto is = [](const LineState& s, bool d, bool r) { return s.dtr == d && s.rts == r; };
    if (is(g_ls[0], true, false)) {
        const bool direct = is(g_ls[1], false, true) && now - g_ls[1].since_us < kResetWindowUs;
        const bool via_both = is(g_ls[1], true, true) && is(g_ls[2], false, true) &&
                              now - g_ls[2].since_us < kResetWindowUs;
        if (direct || via_both) post(Event::RomBoot, "esptool reset sequence");
    }
#else
    (void)now;
    (void)rts;
#endif
}

int cdc_read(uint8_t* buf, size_t n, uint32_t timeout_ms) {
    return static_cast<int>(xStreamBufferReceive(g_rx, buf, n, pdMS_TO_TICKS(timeout_ms)));
}

bool cdc_connected() { return g_running && tud_cdc_n_connected(0); }

void cdc_write(const char* data, size_t n) {
    int stalled = 0;
    while (n > 0) {
        if (!cdc_connected()) return;
        size_t q = tinyusb_cdcacm_write_queue(TINYUSB_CDC_ACM_0, reinterpret_cast<const uint8_t*>(data), n);
        data += q;
        n -= q;
        tinyusb_cdcacm_write_flush(TINYUSB_CDC_ACM_0, 0);  // start sending now: long output flows
        if (n == 0) break;
        if (q > 0) {
            stalled = 0;
        } else if (++stalled > 500) {  // ~0.5 s with no room: the terminal is not reading; drop the rest
            return;
        } else {
            vTaskDelay(1);
        }
    }
}

// ---- drive ----

void note_write(uint32_t bytes) {
    const int64_t now = esp_timer_get_time();
    taskENTER_CRITICAL(&g_mux);
    g_last_write_us = now;
    g_bytes_since_give += bytes;
    if (now - g_give_us < kGraceUs) {
        g_grace_bytes += bytes;
        if (g_grace_bytes > kGraceBytes) g_dirty = true;
    } else {
        g_dirty = true;
    }
    taskEXIT_CRITICAL(&g_mux);
}

void set_sense_for(uint8_t lun, esp_err_t err, uint8_t medium_asc) {
    if (err == ESP_ERR_INVALID_STATE)
        tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x3A, 0x00);  // medium not present
    else if (err == ESP_ERR_INVALID_SIZE)
        tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x21, 0x00);  // address out of range
    else
        tud_msc_set_sense(lun, SCSI_SENSE_MEDIUM_ERROR, medium_asc, 0x00);
}

void pad(uint8_t* dst, size_t n, const char* s) {
    size_t len = strlen(s);
    memset(dst, ' ', n);
    memcpy(dst, s, len < n ? len : n);
}

// Runs inside esp_restart(), before the CPU resets. The USB controller (DWC2) moves data with its own DMA
// (CONFIG_TINYUSB_MODE_DMA), and a software restart does not reset it: esp_system_reset_modules_on_exit() resets
// Wi-Fi, Bluetooth, timers, SPI, UART, GDMA, crypto and the SD host, but not USB. Left running, it kept writing what
// the PC sent (Windows polls the drive every second) to the old firmware's buffer address, which in the next
// firmware is other memory. Found 2026-12-11: after an update the new firmware panicked as the scheduler started,
// with "USBC" (the start of a USB drive command) in a task's control block, and went back to the old one.
void stop_usb_for_restart() {
    if (g_running) tud_disconnect();  // the PC sees an unplug, not a device that stopped answering
    SET_PERI_REG_MASK(SYSTEM_PERIP_RST_EN0_REG, SYSTEM_USB_RST);  // reset the controller: its DMA stops
    CLEAR_PERI_REG_MASK(SYSTEM_PERIP_RST_EN0_REG, SYSTEM_USB_RST);
}

}  // namespace

// ---- interface to usbdev.cpp ----

esp_err_t tusb_start() {
    g_rx = xStreamBufferCreate(1024, 1);
    ESP_RETURN_ON_FALSE(g_rx, ESP_ERR_NO_MEM, TAG, "rx buffer");
    ESP_RETURN_ON_ERROR(setup_phy(), TAG, "phy");

    tinyusb_config_t cfg = {};
    cfg.port = TINYUSB_PORT_FULL_SPEED_0;
    cfg.phy.skip_setup = true;  // set up above, with the VBUS sense inverted
    cfg.phy.self_powered = false;
    cfg.phy.vbus_monitor_io = -1;
    cfg.task.size = 6144;  // drive writes run in this task (wear levelling, flash erase)
    cfg.task.priority = 5;
    cfg.task.xCoreID = 0;  // core 0: USB and files; core 1 is for sound and LEDs
    cfg.event_cb = on_usb_event;
    ESP_RETURN_ON_ERROR(esp_register_shutdown_handler(stop_usb_for_restart), TAG, "shutdown handler");
    ESP_RETURN_ON_ERROR(tinyusb_driver_install(&cfg), TAG, "tinyusb_driver_install");

    tinyusb_config_cdcacm_t acm = {};
    acm.cdc_port = TINYUSB_CDC_ACM_0;
    acm.callback_rx = cdc_rx;
    acm.callback_line_state_changed = cdc_line_state;
    acm.callback_line_coding_changed = cdc_line_coding;
    ESP_RETURN_ON_ERROR(tinyusb_cdcacm_init(&acm), TAG, "tinyusb_cdcacm_init");
    g_running = true;

    return start_console({cdc_read, cdc_write, cdc_connected});
}

bool tusb_running() { return g_running; }
bool host_mounted() { return g_running && tud_mounted(); }
bool host_suspended() { return g_running && tud_suspended(); }
bool serial_open() { return cdc_connected(); }

bool vbus_present() {
#if CONFIG_NERF_USB_VBUS_SENSE
    return gpio_get_level(pins::USB_PGOOD) == NERF_USB_PRESENT_LEVEL;
#else
    return true;
#endif
}

void disconnect() {
    if (g_running) tud_disconnect();
}

void on_owner(storage::Owner now) {
    if (now != storage::Owner::Pc) return;
    taskENTER_CRITICAL(&g_mux);
    g_give_us = esp_timer_get_time();
    g_last_write_us = 0;
    g_bytes_since_give = 0;
    g_grace_bytes = 0;
    g_dirty = false;
    g_attention = true;
    taskEXIT_CRITICAL(&g_mux);
}

DriveStats drive_stats() {
    taskENTER_CRITICAL(&g_mux);
    DriveStats s{g_bytes_since_give, g_last_write_us, g_dirty};
    taskEXIT_CRITICAL(&g_mux);
    return s;
}

}  // namespace usbdev::detail

// ---- TinyUSB MSC callbacks (TinyUSB task) ----

using namespace usbdev::detail;

extern "C" {

bool __wrap_tud_msc_test_unit_ready_cb(uint8_t lun);
void __wrap_tud_msc_capacity_cb(uint8_t lun, uint32_t* block_count, uint16_t* block_size);
int32_t __wrap_tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t offset, void* buffer, uint32_t bufsize);
int32_t __wrap_tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset, uint8_t* buffer, uint32_t bufsize);

// Ready only while the PC owns the drive. The first time after a hand-over, report "medium may have changed" so
// the PC reads the volume again.
bool __wrap_tud_msc_test_unit_ready_cb(uint8_t lun) {
    if (storage::owner() != storage::Owner::Pc) {
        tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x3A, 0x00);  // medium not present
        return false;
    }
    taskENTER_CRITICAL(&g_mux);
    const bool attention = g_attention;
    g_attention = false;
    taskEXIT_CRITICAL(&g_mux);
    if (attention) {
        tud_msc_set_sense(lun, SCSI_SENSE_UNIT_ATTENTION, 0x28, 0x00);  // not ready to ready change
        return false;
    }
    return true;
}

void __wrap_tud_msc_capacity_cb(uint8_t, uint32_t* block_count, uint16_t* block_size) {
    const uint32_t size = storage::host::sector_size();
    *block_count = storage::host::sector_count();
    *block_size = static_cast<uint16_t>(size ? size : 512);
}

int32_t __wrap_tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t offset, void* buffer, uint32_t bufsize) {
    esp_err_t err = storage::host::read(lba, offset, buffer, bufsize);
    if (err == ESP_OK) return static_cast<int32_t>(bufsize);
    set_sense_for(lun, err, 0x11);  // unrecovered read error
    return -1;
}

// Written straight away in this task (esp_tinyusb defers it; doing it here keeps the hand-over simple: a write has
// finished when the callback returns).
int32_t __wrap_tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset, uint8_t* buffer, uint32_t bufsize) {
    esp_err_t err = storage::host::write(lba, offset, buffer, bufsize);
    if (err == ESP_OK) {
        note_write(bufsize);
        return static_cast<int32_t>(bufsize);
    }
    if (err != ESP_ERR_INVALID_STATE) ESP_LOGE(TAG, "drive write at sector %u: %s", (unsigned)lba, esp_err_to_name(err));
    set_sense_for(lun, err, 0x0C);  // write error
    return -1;
}

// Eject from the PC (Windows "Eject", macOS unmount): the firmware takes the drive back. START STOP UNIT cannot be
// wrapped like the callbacks above: TinyUSB's msc_device.c defines a weak tud_msc_start_stop_cb in the same object
// that calls it, so --wrap does not apply and esp_tinyusb's version runs (it only asks esp_tinyusb's storage layer,
// which is not used here, to unmount). This callback is weak in TinyUSB and not defined by esp_tinyusb, and TinyUSB
// calls it for START STOP UNIT once the command's status has gone to the PC.
void tud_msc_scsi_complete_cb(uint8_t, uint8_t const scsi_cmd[16]) {
    if (scsi_cmd[0] != SCSI_CMD_START_STOP_UNIT) return;
    const bool start = scsi_cmd[4] & 0x01;
    const bool load_eject = scsi_cmd[4] & 0x02;
    if (load_eject && !start) post(Event::Eject);
}

// Weak in TinyUSB and not defined by esp_tinyusb: the names the PC shows for the drive. Space padded.
uint32_t tud_msc_inquiry2_cb(uint8_t, scsi_inquiry_resp_t* resp, uint32_t) {
    pad(resp->vendor_id, sizeof resp->vendor_id, "NERF");
    pad(resp->product_id, sizeof resp->product_id, "Blaster drive");
    pad(resp->product_rev, sizeof resp->product_rev, "1.0");
    return sizeof(scsi_inquiry_resp_t);
}

}  // extern "C"

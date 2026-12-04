// usbdev: starts USB in the configured mode, runs the task that hands the drive between the PC and the firmware,
// and the usb.* test commands. See README.md in this folder for the rules as implemented.
#include "usbdev/usbdev.h"

#include <atomic>
#include <cstring>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "fwupdate/fwupdate.h"
#include "nerf_core/hwtest.h"
#include "nerf_core/json.h"
#include "soc/rtc_cntl_reg.h"
#include "soc/soc.h"
#include "storage/storage.h"
#include "usbdev_internal.h"

namespace usbdev {
namespace detail {
namespace {

const char* TAG = "usbdev";

struct Msg {
    Event event;
    const char* why;
};
QueueHandle_t g_queue = nullptr;
bool g_inited = false;

#if CONFIG_NERF_USB_MODE_TINYUSB
// Counters for usb.status (written by the usbdev task only).
std::atomic<uint32_t> g_gives{0};
std::atomic<uint32_t> g_takes{0};
std::atomic<const char*> g_last_take{"none"};
// usbdev task only
bool g_want_pc = false;  // the PC should have the drive whenever the firmware does not need it
int64_t g_next_try_us = 0;

void give_to_pc(uint32_t wait_ms) {
    if (storage::owner() == storage::Owner::Pc) return;
    esp_err_t err = storage::host::give(wait_ms);
    if (err == ESP_OK) {
        ++g_gives;
        ESP_LOGI(TAG, "drive given to the PC");
    } else if (err != ESP_ERR_TIMEOUT) {
        ESP_LOGW(TAG, "cannot give the drive to the PC: %s", esp_err_to_name(err));
    }
}

void take_from_pc(const char* reason) {
    if (storage::owner() != storage::Owner::Pc) return;
    if (storage::host::take(reason, true) == ESP_OK) {
        ++g_takes;
        g_last_take = reason;
    }
}

void handle(const Msg& m) {
    switch (m.event) {
        case Event::Attached:  // the PC set the device up: it gets the drive
            g_want_pc = true;
            give_to_pc(2000);
            break;
        case Event::Detached:  // unplugged, or the PC reset the bus
            g_want_pc = false;
            take_from_pc("unplug");
            break;
        case Event::Eject:  // stays with the firmware until the next attach or `usb.drive pc`
            g_want_pc = false;
            take_from_pc("eject");
            break;
        case Event::DriveToPc:
            g_want_pc = true;
            give_to_pc(2000);
            break;
        case Event::DriveToApp:
            g_want_pc = false;
            take_from_pc("command");
            break;
        case Event::RomBoot:
            restart_to_bootloader(m.why ? m.why : "request");
    }
}

void tick() {
    const int64_t now = esp_timer_get_time();
    if (storage::owner() == storage::Owner::Pc) {
        DriveStats s = drive_stats();
        if (!host_mounted() || !vbus_present()) {  // missed detach, or USB power gone
            g_want_pc = false;
            take_from_pc("unplug");
        } else if (s.dirty && now - s.last_write_us >= CONFIG_NERF_USB_IDLE_MS * 1000LL) {
            take_from_pc("idle");  // reload hooks run here
#if !CONFIG_NERF_USB_GIVE_BACK
            g_want_pc = false;
#endif
            g_next_try_us = now + 300 * 1000;  // give the PC a moment to notice "no medium"
        }
    } else if (g_want_pc && host_mounted() && now >= g_next_try_us) {
        give_to_pc(0);  // waits for nobody: a busy drive is retried
        g_next_try_us = now + 200 * 1000;
    }
}
#else
void handle(const Msg& m) {
    if (m.event == Event::RomBoot) restart_to_bootloader(m.why ? m.why : "request");
}
void tick() {}
#endif

void usb_task(void*) {
    for (;;) {
        Msg m;
        if (xQueueReceive(g_queue, &m, pdMS_TO_TICKS(100)) == pdTRUE) handle(m);
        tick();
    }
}

// ---- commands and status ----

const char* mode_name() {
#if CONFIG_NERF_USB_MODE_TINYUSB
    return "tinyusb";
#else
    return "usb_serial_jtag";
#endif
}

hwtest::Result cmd_status(hwtest::Context& c) {
#if CONFIG_NERF_USB_MODE_TINYUSB
    const storage::Owner o = storage::owner();
    const DriveStats s = drive_stats();
    c.printf("mode: USB drive and serial console (TinyUSB), stack %s\n", tusb_running() ? "running" : "NOT running");
    c.printf("PC: %s%s; serial port %s\n", host_mounted() ? "connected" : "not connected",
             host_suspended() ? " (suspended)" : "", serial_open() ? "open" : "closed");
#if CONFIG_NERF_USB_VBUS_SENSE
    c.printf("USB power (USB_PGOOD): %s\n", vbus_present() ? "present" : "absent");
#else
    c.printf("USB power: not sensed (CONFIG_NERF_USB_VBUS_SENSE off)\n");
#endif
    c.printf("drive: %s\n", o == storage::Owner::Pc    ? "with the PC"
                            : o == storage::Owner::App ? "with the firmware"
                                                       : "not available");
    if (o == storage::Owner::Pc) {
        if (s.last_write_us)
            c.printf("PC wrote %u KB since it got the drive, last %lld ms ago%s\n",
                     static_cast<unsigned>(s.bytes_since_give / 1024),
                     (esp_timer_get_time() - s.last_write_us) / 1000, s.dirty ? "" : " (start-up housekeeping)");
        else
            c.printf("PC has not written since it got the drive\n");
    }
    c.printf("hand-overs: %u to the PC, %u back (last: %s)\n", static_cast<unsigned>(g_gives.load()),
             static_cast<unsigned>(g_takes.load()), g_last_take.load());
    return tusb_running() ? hwtest::Result::Pass : hwtest::Result::Fail;
#else
    c.printf("mode: development, USB-Serial/JTAG (no drive). Build without config/usb_jtag.defaults for the drive.\n");
    return hwtest::Result::Info;
#endif
}

hwtest::Result cmd_bootloader(hwtest::Context& c) {
    c.printf("restarting into the ROM bootloader. It appears as \"USB JTAG/serial debug unit\" (303A:1001), a\n"
             "different serial port from this one. Flash with: idf.py -p <that port> flash\n");
    post(Event::RomBoot, "usb.bootloader");
    return hwtest::Result::Info;
}

hwtest::Result cmd_drive(hwtest::Context& c) {
#if CONFIG_NERF_USB_MODE_TINYUSB
    const char* to = c.arg(1, "");
    if (strcmp(to, "pc") == 0) {
        post(Event::DriveToPc);
    } else if (strcmp(to, "fw") == 0 || strcmp(to, "app") == 0) {
        post(Event::DriveToApp);
    } else if (*to) {
        c.printf("usage: usb.drive [pc|fw]\n");
        return hwtest::Result::Fail;
    }
    if (*to) {
        for (int i = 0; i < 30; ++i) {  // up to 3 s
            vTaskDelay(pdMS_TO_TICKS(100));
            storage::Owner o = storage::owner();
            if ((strcmp(to, "pc") == 0) == (o == storage::Owner::Pc) && o != storage::Owner::None) break;
        }
    }
    c.printf("drive is with %s\n", storage::owner() == storage::Owner::Pc    ? "the PC"
                                   : storage::owner() == storage::Owner::App ? "the firmware"
                                                                             : "nobody (not available)");
    if (strcmp(to, "pc") == 0 && !host_mounted()) c.printf("(no PC connected: it goes to the PC when one is)\n");
    return hwtest::Result::Info;
#else
    c.printf("no USB drive in development mode\n");
    return hwtest::Result::Skip;
#endif
}

void status(hwtest::JsonWriter& w) {
    w.begin_object().kv("mode", mode_name());
#if CONFIG_NERF_USB_MODE_TINYUSB
    const DriveStats s = drive_stats();
    w.kv("running", tusb_running())
        .kv("connected", host_mounted())
        .kv("suspended", host_suspended())
        .kv("serial_open", serial_open())
        .kv("drive", storage::owner_name(storage::owner()))
        .kv("pc_written_kb", static_cast<unsigned long>(s.bytes_since_give / 1024))
        .kv("gives", static_cast<unsigned long>(g_gives.load()))
        .kv("takes", static_cast<unsigned long>(g_takes.load()))
        .kv("last_take", g_last_take.load());
#if CONFIG_NERF_USB_VBUS_SENSE
    w.kv("usb_power", vbus_present());
#else
    w.key("usb_power").null();
#endif
#endif
    w.end_object();
}

#if CONFIG_NERF_USB_MODE_TINYUSB
bool usb_ok() { return tusb_running(); }
#endif

}  // namespace

void post(Event e, const char* why) {
    if (!g_queue) return;
    Msg m{e, why};
    xQueueSend(g_queue, &m, 0);
}

}  // namespace detail

using namespace detail;

esp_err_t init() {
    if (g_inited) return ESP_OK;
    g_inited = true;
    // Firmware update first: if system/firmware.bin is on the drive it is installed now and the board restarts.
    hwtest::note_init("fwupdate", fwupdate::init());

    g_queue = xQueueCreate(8, sizeof(Msg));
    ESP_RETURN_ON_FALSE(g_queue, ESP_ERR_NO_MEM, TAG, "queue");
    hwtest::add({"usb.status", "", "USB mode, PC connection, drive owner and hand-overs", cmd_status, hwtest::kAuto});
    hwtest::add({"usb.bootloader", "", "Restart into the ROM bootloader for esptool (new serial port)", cmd_bootloader,
                 hwtest::kDestructive});
    hwtest::add({"usb.drive", "[pc|fw]", "Show or move the USB drive between the PC and the firmware", cmd_drive,
                 hwtest::kNone});
    hwtest::add_status("usb", status);
    BaseType_t ok = xTaskCreatePinnedToCore(usb_task, "usbdev", 8192, nullptr, 4, nullptr, 0);
    ESP_RETURN_ON_FALSE(ok == pdPASS, ESP_ERR_NO_MEM, TAG, "task");

#if CONFIG_NERF_USB_MODE_TINYUSB
    storage::host::set_owner_listener(on_owner);
    fwupdate::add_health_check("usb", usb_ok);
    ESP_RETURN_ON_ERROR(tusb_start(), TAG, "TinyUSB");
    ESP_LOGI(TAG, "USB drive and serial console started");
#else
    ESP_RETURN_ON_ERROR(usj_start(), TAG, "USB-Serial/JTAG console");
    ESP_LOGI(TAG, "development mode: USB stays with the USB-Serial/JTAG");
#endif
    return ESP_OK;
}

bool host_connected() {
#if CONFIG_NERF_USB_MODE_TINYUSB
    return host_mounted();
#else
    return false;
#endif
}

void restart_to_bootloader(const char* why) {
    ESP_LOGW(TAG, "restarting into the ROM bootloader (%s)", why);
    vTaskDelay(pdMS_TO_TICKS(200));  // let the console's last lines go out
#if CONFIG_NERF_USB_MODE_TINYUSB
    // Leave the bus so the PC forgets this device, then hand the chip's internal USB PHY back to the
    // USB-Serial/JTAG. The PHY selection is in an RTC register that a software restart keeps, and the ROM's
    // download mode talks over the USB-Serial/JTAG.
    disconnect();
    vTaskDelay(pdMS_TO_TICKS(100));
    REG_SET_BIT(RTC_CNTL_USB_CONF_REG, RTC_CNTL_SW_HW_USB_PHY_SEL);  // software chooses the PHY's owner...
    REG_CLR_BIT(RTC_CNTL_USB_CONF_REG, RTC_CNTL_SW_USB_PHY_SEL);     // ...and it is the USB-Serial/JTAG
#endif
    REG_WRITE(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);  // the ROM clears it when it starts
    esp_restart();
}

}  // namespace usbdev

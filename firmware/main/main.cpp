// Nerf board firmware: start-up order and the hardware test commands that belong to no single module.
//
// Each device is its own component under components/. A module's init() brings its hardware up and registers its
// test commands and status with nerf_core/hwtest. A module that fails to start is reported (status "init", and on
// the console) and the rest still start, so a partly working board can still be tested.

#include <cstdio>

#include "audio/audio.h"
#include "board/board.h"
#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "fwupdate/fwupdate.h"
#include "imu/imu.h"
#include "inputs/inputs.h"
#include "leds/leds.h"
#include "link/link.h"
#include "nerf_core/hwtest.h"
#include "nerf_core/json.h"
#include "net/net.h"
#include "nvs_flash.h"
#include "player.h"
#include "power/power.h"
#include "sdkconfig.h"
#include "settings.h"
#include "status_led/status_led.h"
#include "storage/storage.h"
#include "usbdev/usbdev.h"

namespace {

const char* TAG = "main";

esp_err_t init_nvs() {
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "erasing NVS (%s)", esp_err_to_name(err));
        nvs_flash_erase();
        err = nvs_flash_init();
    }
    return err;
}

void sys_status(hwtest::JsonWriter& w) {
    const esp_app_desc_t* app = esp_app_get_description();
    w.begin_object()
        .kv("version", app->version)
        .kv("built", app->date)
        .kv("uptime_ms", static_cast<long long>(esp_timer_get_time() / 1000))
        .kv("heap_free", static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)))
        .kv("psram_free", static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)))
        .kv("hardware", NERF_IS_DEVKIT ? "devkit" : "rev_b")
        .end_object();
}

hwtest::Result cmd_info(hwtest::Context& c) {
    const esp_app_desc_t* app = esp_app_get_description();
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    c.printf("firmware %s (%s %s), ESP-IDF %s\n", app->version, app->date, app->time, app->idf_ver);
    c.printf("chip rev %d.%d, %d cores, hardware %s\n", chip.revision / 100, chip.revision % 100, chip.cores,
             NERF_IS_DEVKIT ? "devkit" : "rev_b");
    c.printf("heap: internal %u free, PSRAM %u free\n", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    bool psram_ok = heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0;
    c.printf("PSRAM %s\n", psram_ok ? "found" : "MISSING");
    return psram_ok ? hwtest::Result::Pass : hwtest::Result::Fail;
}

hwtest::Result cmd_pins(hwtest::Context& c) {
    c.printf("Pins (generated from design.py MCU_PINS):\n");
#define P(n) c.printf("  %-11s GPIO%d\n", #n, NERF_PIN_##n)
    P(PWR_HOLD); P(TRIG_SENSE); P(MODE); P(BOOT); P(USB_PGOOD); P(CHG_STAT); P(VBAT_SENSE); P(STATUS_LED);
    P(LED_EN); P(LED_CLK); P(LED_DATA); P(AMP_SD); P(I2S_BCLK); P(I2S_LRCLK); P(I2S_DOUT); P(I2C_SDA);
    P(I2C_SCL); P(IMU_INT);
#undef P
    return hwtest::Result::Info;
}

hwtest::Result cmd_reboot(hwtest::Context& c) {
    c.printf("restarting\n");
    fflush(stdout);
    esp_restart();
    return hwtest::Result::Info;
}

// Start one module and record the result. A failure never stops the others.
void start(const char* name, esp_err_t (*init)()) { hwtest::note_init(name, init()); }

bool leds_lit() { return leds::status().powered; }

// For audio::set_file_access: hold the drive while a sound file loads, borrowing it from the PC if it has it (a sound
// the user asked for, from the web page or the console).
void* drive_begin() {
    auto* a = new storage::Access(storage::Access::kBorrow, 2000);
    if (a->ok()) return a;
    delete a;
    return nullptr;
}
void drive_end(void* token) { delete static_cast<storage::Access*>(token); }

// Connect the modules to each other here, so no driver depends on another driver: the power manager turns sound and
// LEDs off in order before it drops PWR_HOLD, the LED current ceiling follows USB power (D7), and the low-battery
// monitor knows when the board is under load.
// The link tells both: settings applies config.json's volume, the player reloads the profile.
void on_file_changed(const char* path) {
    settings::on_file_changed(path);
    player::on_file_changed(path);
}

void wire() {
    power::add_shutdown_hook(player::off, power::HookStage::Sound);  // first: no new sounds or frames
    power::add_shutdown_hook(audio::off, power::HookStage::Sound);
    power::add_shutdown_hook(leds::off, power::HookStage::Lights);
    power::add_load_probe(audio::playing);
    power::add_load_probe(leds_lit);
    power::add_usb_listener(leds::set_usb_present);
    leds::set_usb_present(power::usb_present());
    nerf_link::set_file_listener(on_file_changed);
    audio::set_file_access({drive_begin, drive_end});  // the web page saved config.json over Bluetooth
}

}  // namespace

extern "C" void app_main() {
    // Power first: the bootloader hook has already set PWR_HOLD; power::init() confirms it and applies the
    // reset-reason rules (firmware-plan.md section 9).
    start("power", power::init);
    start("status_led", status_led::init);
    start("nvs", init_nvs);
    start("storage", storage::init);
    start("config", settings::init);  // config.json -> sound volume; before USB can hand the drive to the PC
    // LEDs before the engine: leds::init sets the build's type and count, then the engine's config.json load sets
    // the LED type, count and order (player.cpp). The other way round, init put the build's type back.
    start("leds", leds::init);
    start("engine", player::init);    // config.json and the active profile, its sounds into PSRAM; before USB too
    start("usbdev", usbdev::init);
    start("link", nerf_link::init);  // Bluetooth: the web page's config link
    start("inputs", inputs::init);
    start("audio", audio::init);
    start("imu", imu::init);
#if CONFIG_NERF_NET_WIFI
    start("net", net::init);  // off by default: Wi-Fi is not used (config/wifi.defaults turns it on)
#endif
    wire();
    player::start();  // the engine runs the profile: boot start blocks, then buttons, motion, sounds and LEDs
    // Every module has started: tell the bootloader this firmware is good, or the next reset rolls an update back.
    fwupdate::confirm_running();

    hwtest::add({"sys.info", "", "Firmware version, chip and memory; fails if PSRAM is missing", cmd_info,
                 hwtest::kAuto});
    hwtest::add({"sys.pins", "", "The pin map this firmware was built with", cmd_pins, hwtest::kNone});
    hwtest::add({"sys.reboot", "", "Restart the firmware (the latch holds: software restart)", cmd_reboot,
                 hwtest::kDestructive});
    hwtest::add_status("sys", sys_status);

    ESP_LOGI(TAG, "ready: %u test commands. Type help.", (unsigned)hwtest::count());
    hwtest::note_init("console", hwtest::start_uart_console());
}

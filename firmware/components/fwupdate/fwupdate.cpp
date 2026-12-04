// Firmware update from system/firmware.bin on the USB drive. See fwupdate.h and components/usbdev/README.md.
#include "fwupdate/fwupdate.h"

#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nerf_core/flash_pause.h"
#include "nerf_core/hwtest.h"
#include "nerf_core/json.h"
#include "nvs.h"
#include "storage/storage.h"

namespace fwupdate {
namespace {

const char* TAG = "fwupdate";
constexpr const char* kDefaultFile = "system/firmware.bin";
constexpr size_t kChunk = 4096;
constexpr int kMaxChecks = 4;

bool g_inited = false;

struct Check {
    const char* name;
    bool (*ok)();
};
Check g_checks[kMaxChecks];
int g_nchecks = 0;

// Last result, for the "fw" status.
portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;
char g_last[112] = "none";

void set_last(const char* msg) {
    taskENTER_CRITICAL(&g_mux);
    strlcpy(g_last, msg, sizeof g_last);
    taskEXIT_CRITICAL(&g_mux);
}

const char* state_name(esp_ota_img_states_t s) {
    switch (s) {
        case ESP_OTA_IMG_NEW: return "new";
        case ESP_OTA_IMG_PENDING_VERIFY: return "pending_verify";
        case ESP_OTA_IMG_VALID: return "valid";
        case ESP_OTA_IMG_INVALID: return "invalid";
        case ESP_OTA_IMG_ABORTED: return "aborted";
        default: return "undefined";
    }
}

const char* running_state() {
    esp_ota_img_states_t st;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) != ESP_OK) return "undefined";
    return state_name(st);
}

enum class Outcome { NoFile, Incomplete, Bad, Same, Failed, Installed };

// Read the image header and walk the segments to find the image length (the same layout esptool writes: header,
// segments, checksum padded to 16 bytes, then an optional SHA-256). The full check is esp_ota_end()'s.
Outcome inspect(FILE* f, long file_size, uint32_t& length, esp_app_desc_t& desc, char* why, size_t why_n) {
    esp_image_header_t h;
    if (fread(&h, 1, sizeof h, f) != sizeof h) {
        snprintf(why, why_n, "too short (%ld bytes) to be a firmware image", file_size);
        return file_size < 1024 ? Outcome::Bad : Outcome::Incomplete;
    }
    if (h.magic != ESP_IMAGE_HEADER_MAGIC) {
        snprintf(why, why_n, "not a firmware image (first byte 0x%02x, not 0xE9)", h.magic);
        return Outcome::Bad;
    }
    if (h.chip_id != ESP_CHIP_ID_ESP32S3) {
        snprintf(why, why_n, "built for another chip (chip id %u, this is an ESP32-S3)", static_cast<unsigned>(h.chip_id));
        return Outcome::Bad;
    }
    if (h.segment_count == 0 || h.segment_count > ESP_IMAGE_MAX_SEGMENTS) {
        snprintf(why, why_n, "bad segment count %u", h.segment_count);
        return Outcome::Bad;
    }
    uint32_t pos = sizeof h;
    bool have_desc = false;
    for (int i = 0; i < h.segment_count; ++i) {
        esp_image_segment_header_t seg;
        if (fseek(f, static_cast<long>(pos), SEEK_SET) != 0 || fread(&seg, 1, sizeof seg, f) != sizeof seg) {
            snprintf(why, why_n, "file ends inside segment %d (%ld bytes so far)", i, file_size);
            return Outcome::Incomplete;
        }
        if (i == 0 && seg.data_len >= sizeof desc && fread(&desc, 1, sizeof desc, f) == sizeof desc)
            have_desc = desc.magic_word == ESP_APP_DESC_MAGIC_WORD;
        if (seg.data_len > 16u * 1024 * 1024) {
            snprintf(why, why_n, "segment %d is impossibly long", i);
            return Outcome::Bad;
        }
        pos += sizeof seg + seg.data_len;
    }
    length = ((pos + 1) + 15) & ~15u;  // checksum byte, padded to 16
    if (h.hash_appended) length += 32;
    if (static_cast<long>(length) > file_size) {
        snprintf(why, why_n, "incomplete: %ld of %u bytes", file_size, static_cast<unsigned>(length));
        return Outcome::Incomplete;
    }
    if (!have_desc) {
        snprintf(why, why_n, "no application description: not an ESP-IDF app image");
        return Outcome::Bad;
    }
    const esp_app_desc_t* me = esp_app_get_description();
    if (strncmp(desc.project_name, me->project_name, sizeof desc.project_name) != 0) {
        snprintf(why, why_n, "for project '%.32s', not '%.32s'", desc.project_name, me->project_name);
        return Outcome::Bad;
    }
    return Outcome::Installed;  // looks right
}

void set_aside(const char* path) {
    char bad[96];
    snprintf(bad, sizeof bad, "%s.bad", path);
    unlink(bad);
    if (rename(path, bad) != 0) unlink(path);
}

// Check and install one image file. rel is relative to the drive. msg gets a one-line result.
Outcome install(const char* rel, char* msg, size_t msg_n) {
    char path[96];
    snprintf(path, sizeof path, "%s/%s", storage::base_path(), rel[0] == '/' ? rel + 1 : rel);
    storage::Access drive(storage::Access::kBorrow, 5000);
    if (!drive.ok()) {
        snprintf(msg, msg_n, "drive not available");
        return Outcome::Failed;
    }
    FILE* f = fopen(path, "rb");
    if (!f) {
        snprintf(msg, msg_n, "no %s", rel);
        return Outcome::NoFile;
    }
    struct stat st = {};
    fstat(fileno(f), &st);
    const long size = static_cast<long>(st.st_size);

    uint32_t length = 0;
    esp_app_desc_t desc = {};
    char why[96] = "";
    Outcome o = inspect(f, size, length, desc, why, sizeof why);
    const esp_partition_t* next = esp_ota_get_next_update_partition(nullptr);
    if (o == Outcome::Installed && !next) {
        snprintf(why, sizeof why, "no free firmware slot in the partition table");
        o = Outcome::Failed;
    }
    if (o == Outcome::Installed && length > next->size) {
        snprintf(why, sizeof why, "%u bytes does not fit the %u-byte slot", static_cast<unsigned>(length),
                 static_cast<unsigned>(next->size));
        o = Outcome::Bad;
    }
    const esp_app_desc_t* me = esp_app_get_description();
    if (o == Outcome::Installed && memcmp(desc.app_elf_sha256, me->app_elf_sha256, sizeof desc.app_elf_sha256) == 0) {
        snprintf(why, sizeof why, "%.32s is already running", desc.version);
        o = Outcome::Same;
    }
    if (o != Outcome::Installed) {
        fclose(f);
        snprintf(msg, msg_n, "%s: %s", rel, why);
        if (o == Outcome::Bad) {
            set_aside(path);
            snprintf(msg, msg_n, "%s rejected (%s); renamed to %s.bad", rel, why, rel);
        } else if (o == Outcome::Same) {
            unlink(path);
            snprintf(msg, msg_n, "%s not installed: %s; file deleted", rel, why);
        }
        return o;
    }

    ESP_LOGI(TAG, "installing %s %.32s (%u bytes) into %s", rel, desc.version, static_cast<unsigned>(length),
             next->label);
    esp_err_t err = ESP_OK;
    {
        flash_pause::Scope pause;  // sound and LEDs pause while the flash is written (owner's decision 2026-12-03)
        esp_ota_handle_t ota = 0;
        err = esp_ota_begin(next, OTA_WITH_SEQUENTIAL_WRITES, &ota);
        uint8_t* buf = err == ESP_OK ? static_cast<uint8_t*>(malloc(kChunk)) : nullptr;
        if (err == ESP_OK && !buf) err = ESP_ERR_NO_MEM;
        if (err == ESP_OK && fseek(f, 0, SEEK_SET) != 0) err = ESP_FAIL;
        for (uint32_t done = 0; err == ESP_OK && done < length;) {
            size_t n = length - done < kChunk ? length - done : kChunk;
            if (fread(buf, 1, n, f) != n) {
                err = ESP_ERR_INVALID_SIZE;
                break;
            }
            err = esp_ota_write(ota, buf, n);
            done += n;
            vTaskDelay(1);  // let other tasks and the idle task run
        }
        free(buf);
        if (ota) {
            if (err == ESP_OK)
                err = esp_ota_end(ota);  // verifies the whole image (checksum, SHA-256, chip revision)
            else
                esp_ota_abort(ota);
        }
        if (err == ESP_OK) err = esp_ota_set_boot_partition(next);
    }
    fclose(f);
    if (err != ESP_OK) {
        if (err == ESP_ERR_OTA_VALIDATE_FAILED || err == ESP_ERR_INVALID_SIZE) {
            set_aside(path);
            snprintf(msg, msg_n, "%s failed verification (%s); renamed to %s.bad", rel, esp_err_to_name(err), rel);
            return Outcome::Bad;
        }
        snprintf(msg, msg_n, "%s not installed: %s", rel, esp_err_to_name(err));
        return Outcome::Failed;
    }
    unlink(path);
    snprintf(msg, msg_n, "installed %.32s %.32s into %s (was %.32s); restarting", desc.project_name, desc.version,
             next->label, me->version);
    return Outcome::Installed;
}

// Install and restart, logging the result. Quiet when there is no file.
Outcome run_update(const char* rel, const char* why) {
    char msg[200];
    Outcome o = install(rel, msg, sizeof msg);
    if (o == Outcome::NoFile) return o;
    set_last(msg);
    storage::log("fwupdate (%s): %s", why, msg);
    if (o == Outcome::Installed) {
        vTaskDelay(pdMS_TO_TICKS(300));
        esp_restart();
    }
    return o;
}

void on_drive_back(const char* reason) {
    char path[64];
    struct stat st;
    snprintf(path, sizeof path, "%s/%s", storage::base_path(), kDefaultFile);
    if (stat(path, &st) == 0) run_update(kDefaultFile, reason);
}

// Write one line to log.txt the first time a firmware is seen to have been rolled back.
void note_rollback() {
    const esp_partition_t* bad = esp_ota_get_last_invalid_partition();
    if (!bad) return;
    esp_app_desc_t d;
    if (esp_ota_get_partition_description(bad, &d) != ESP_OK) return;
    nvs_handle_t h;
    if (nvs_open("fwupdate", NVS_READWRITE, &h) != ESP_OK) return;
    uint8_t seen[8] = {};
    size_t n = sizeof seen;
    bool known = nvs_get_blob(h, "rb_sha", seen, &n) == ESP_OK && n == sizeof seen &&
                 memcmp(seen, d.app_elf_sha256, sizeof seen) == 0;
    if (!known) {
        char msg[160];
        snprintf(msg, sizeof msg, "firmware %.32s in %s did not pass its start-up check; went back to %.32s", d.version,
                 bad->label, esp_app_get_description()->version);
        set_last(msg);
        storage::log("fwupdate: %s", msg);
        nvs_set_blob(h, "rb_sha", d.app_elf_sha256, sizeof seen);
        nvs_commit(h);
    }
    nvs_close(h);
}

hwtest::Result cmd_info(hwtest::Context& c) {
    const esp_partition_t* run = esp_ota_get_running_partition();
    const esp_partition_t* boot = esp_ota_get_boot_partition();
    const esp_partition_t* next = esp_ota_get_next_update_partition(nullptr);
    const esp_app_desc_t* app = esp_app_get_description();
    c.printf("running: %s at 0x%06x (%u KB), state %s\n", run->label, static_cast<unsigned>(run->address),
             static_cast<unsigned>(run->size / 1024), running_state());
    c.printf("firmware: %.32s %.32s, built %.16s %.16s, ESP-IDF %.32s\n", app->project_name, app->version, app->date,
             app->time, app->idf_ver);
    c.printf("boot slot: %s; next update goes to %s\n", boot ? boot->label : "?", next ? next->label : "(none)");
    const esp_partition_t* bad = esp_ota_get_last_invalid_partition();
    esp_app_desc_t d;
    if (bad && esp_ota_get_partition_description(bad, &d) == ESP_OK)
        c.printf("last rejected: %.32s in %s\n", d.version, bad->label);
    c.printf("rollback possible: %s\n", esp_ota_check_rollback_is_possible() ? "yes" : "no");
    taskENTER_CRITICAL(&g_mux);
    char last[sizeof g_last];
    strlcpy(last, g_last, sizeof last);
    taskEXIT_CRITICAL(&g_mux);
    c.printf("last update: %s\n", last);
    return next ? hwtest::Result::Pass : hwtest::Result::Fail;
}

hwtest::Result cmd_update(hwtest::Context& c) {
    const char* rel = c.arg(1, kDefaultFile);
    c.printf("checking %s (sound and LEDs pause while it is written)...\n", rel);
    char msg[200];
    Outcome o = install(rel, msg, sizeof msg);
    c.printf("%s\n", msg);
    if (o == Outcome::NoFile) return hwtest::Result::Fail;
    set_last(msg);
    storage::log("fwupdate (command): %s", msg);
    if (o != Outcome::Installed) return o == Outcome::Same ? hwtest::Result::Info : hwtest::Result::Fail;
    c.printf("@result fw.update PASS\n");  // the restart cuts the normal result line off
    vTaskDelay(pdMS_TO_TICKS(300));
    esp_restart();
    return hwtest::Result::Pass;
}

void status(hwtest::JsonWriter& w) {
    const esp_partition_t* run = esp_ota_get_running_partition();
    char last[sizeof g_last];
    taskENTER_CRITICAL(&g_mux);
    strlcpy(last, g_last, sizeof last);
    taskEXIT_CRITICAL(&g_mux);
    w.begin_object()
        .kv("version", esp_app_get_description()->version)
        .kv("partition", run ? run->label : "?")
        .kv("state", running_state())
        .kv("last", last)
        .end_object();
}

bool storage_ok() { return storage::owner() != storage::Owner::None; }

}  // namespace

esp_err_t init() {
    if (g_inited) return ESP_OK;
    g_inited = true;
    add_health_check("storage", storage_ok);
    hwtest::add({"fw.info", "", "Running firmware slot, version and update state", cmd_info, hwtest::kAuto});
    hwtest::add({"fw.update", "[path]", "Install a firmware file from the drive and restart (default system/firmware.bin)",
                 cmd_update, hwtest::kDestructive});
    hwtest::add_status("fw", status);
    storage::add_reload_hook(on_drive_back);
    ESP_LOGI(TAG, "running %s from %s (%s)", esp_app_get_description()->version, esp_ota_get_running_partition()->label,
             running_state());
    if (storage::owner() == storage::Owner::None) return ESP_ERR_INVALID_STATE;
    note_rollback();
    on_drive_back("boot");  // restarts if it installs
    return ESP_OK;
}

void add_health_check(const char* name, bool (*ok)()) {
    if (g_nchecks < kMaxChecks) g_checks[g_nchecks++] = {name, ok};
}

void confirm_running() {
    esp_ota_img_states_t st;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) != ESP_OK ||
        st != ESP_OTA_IMG_PENDING_VERIFY)
        return;
    const char* version = esp_app_get_description()->version;
    for (int i = 0; i < g_nchecks; ++i) {
        if (!g_checks[i].ok()) {
            ESP_LOGE(TAG, "new firmware %s failed its start-up check (%s): going back", version, g_checks[i].name);
            if (storage::owner() != storage::Owner::None)
                storage::log("fwupdate: new firmware %s failed its start-up check (%s); going back", version,
                             g_checks[i].name);
            esp_ota_mark_app_invalid_rollback_and_reboot();
            return;  // only if there is nothing to go back to
        }
    }
    esp_ota_mark_app_valid_cancel_rollback();
    char msg[96];
    snprintf(msg, sizeof msg, "firmware %.32s started and is confirmed", version);
    set_last(msg);
    storage::log("fwupdate: %s", msg);
}

}  // namespace fwupdate

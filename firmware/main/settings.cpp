// config.json -> the drivers. See settings.h.
#include "settings.h"

#include <strings.h>

#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "audio/audio.h"
#include "engine/profile.h"
#include "engine/value.h"
#include "esp_log.h"
#include "nerf_core/hwtest.h"
#include "nerf_core/json.h"
#include "storage/storage.h"

namespace settings {
namespace {

const char* TAG = "settings";
constexpr const char* kFile = "config.json";
constexpr long kMaxBytes = 64 * 1024;

std::mutex g_mx;  // one reload at a time; guards the status below
std::string g_state = "not read";  // "ok", "missing", "busy", or why it could not be read
std::string g_reason;
int g_errors = 0;
int g_warnings = 0;
std::vector<engine::Issue> g_issues;  // from the last read, for cfg.reload

// Reads the whole file. false with why on failure; why is "missing" if there is no file.
// borrow: take the drive from the PC for the read (a reload a person asked for).
bool read_file(std::string& text, std::string& why, bool borrow) {
    if (storage::owner() == storage::Owner::None) {
        why = "no drive";
        return false;
    }
    storage::Access a(borrow ? storage::Access::kBorrow : storage::Access::kNoBorrow, borrow ? 2000 : 500);
    if (!a.ok()) {
        why = "busy";  // the PC has the drive: read again when it gives it back
        return false;
    }
    char path[64];
    snprintf(path, sizeof path, "%s/%s", storage::base_path(), kFile);
    FILE* f = fopen(path, "rb");
    if (!f) {
        why = "missing";
        return false;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0 || n > kMaxBytes) {
        fclose(f);
        why = "larger than 64 KB";
        return false;
    }
    text.resize(static_cast<size_t>(n));
    size_t got = n ? fread(&text[0], 1, text.size(), f) : 0;
    fclose(f);
    if (got != text.size()) {
        why = "read error";
        return false;
    }
    return true;
}

void status(hwtest::JsonWriter& w) {
    std::lock_guard<std::mutex> l(g_mx);
    w.begin_object()
        .kv("file", g_state.c_str())
        .kv("reason", g_reason.c_str())
        .kv("errors", g_errors)
        .kv("warnings", g_warnings)
        .kv("volume", static_cast<double>(audio::volume()), 2)
        .end_object();
}

hwtest::Result cmd_reload(hwtest::Context& c) {
    reload("command");
    std::lock_guard<std::mutex> l(g_mx);
    c.printf("config.json: %s; volume %.2f x ceiling %.2f\n", g_state.c_str(), static_cast<double>(audio::volume()),
             static_cast<double>(audio::kVolumeCeiling));
    for (const auto& i : g_issues)
        c.printf("  %s %s: %s\n", i.level == engine::Level::Error ? "error" : "warning", i.where.c_str(), i.msg.c_str());
    if (g_state == "ok" || g_state == "missing") return g_errors ? hwtest::Result::Fail : hwtest::Result::Pass;
    return hwtest::Result::Fail;
}

}  // namespace

void reload(const char* reason) {
    std::lock_guard<std::mutex> l(g_mx);
    g_reason = reason;
    g_issues.clear();
    g_errors = g_warnings = 0;

    std::string text, why;
    engine::BoardConfig board;  // defaults, used when there is no file
    if (!read_file(text, why, strcmp(reason, "command") == 0)) {
        if (why == "busy") {
            // Keep what is applied: the PC has the drive, and the reload hook reads it when the PC is done.
            g_state = why;
            ESP_LOGI(TAG, "config.json (%s): the PC has the drive; read later", reason);
            return;
        }
        g_state = why;
        if (why != "missing") ESP_LOGW(TAG, "config.json (%s): %s", reason, why.c_str());
    } else {
        engine::Value v;
        engine::ParseError pe;
        if (!engine::parse_json(text, v, &pe)) {
            g_state = "not valid JSON: " + pe.to_string();
            ESP_LOGW(TAG, "config.json (%s): %s; keeping the current settings", reason, g_state.c_str());
            return;  // a half-saved or mistyped file must not reset the volume
        }
        engine::load_board_config(v, board, g_issues);
        g_state = "ok";
        for (const auto& i : g_issues) (i.level == engine::Level::Error ? g_errors : g_warnings)++;
    }
    audio::set_volume(board.volume);
    ESP_LOGI(TAG, "config.json (%s): %s, volume %.2f, %d error(s), %d warning(s)", reason, g_state.c_str(),
             static_cast<double>(board.volume), g_errors, g_warnings);
}

void on_drive_back(const char* reason) { reload("usb"); (void)reason; }

void on_file_changed(const char* path) {
    if (strcasecmp(path, kFile) == 0) reload("link");  // FAT names are not case-sensitive
}

esp_err_t init() {
    hwtest::add({"cfg.reload", "", "Read config.json again and apply it (sound volume); lists its problems", cmd_reload,
                 hwtest::kNone});
    hwtest::add_status("config", status);
    storage::add_reload_hook(on_drive_back);
    reload("boot");
    return ESP_OK;
}

}  // namespace settings

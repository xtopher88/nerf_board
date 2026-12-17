// The requests the board answers over the link (firmware-plan.md section 10, "First commands").
//
//   hello                                    -> fw, proto, max_frame, chunk, mtu, hw, name, transport
//   status                                   -> status: every module's status (as `status` on the console)
//   exec {line}                              -> result, text: one hardware test command (as on the console)
//   file.list {path}                         -> entries: [{name, size, dir}]
//   file.read {path, at, len}                -> data, size, eof
//   file.write {path, at, data}              -> size: appends to <path>.part; at 0 starts it (and makes folders)
//   file.commit {path, size, crc32}          -> checks <path>.part, then renames it to <path>
//   file.delete {path}                       -> removes a file or an empty folder
//   file.rename {path, to}                   -> renames a file or folder; to must not exist
//   file.stat {path}                         -> size, crc32: whether a file on the board is the same as one to send
//   reboot                                   -> restarts after the reply
//
// Paths are relative to the drive's top ("profiles/rifle/profile.json"); a leading / is allowed, and ".." is not.
// While file requests come, the link holds the drive (the PC sees no medium); it gives it back 3 s after the last.
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "board/board.h"
#include "engine/value.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "link/link.h"
#include "link_internal.h"
#include "nerf_core/flash_pause.h"
#include "nerf_core/hwtest.h"
#include "nerf_core/json.h"
#include "sdkconfig.h"
#include "storage/storage.h"


namespace nerf_link {
namespace {

const char* TAG = "link_cmd";

constexpr int kProtocol = 1;
constexpr size_t kExecTextMax = 3200;      // fits a reply frame with the rest of the message
constexpr int64_t kFilesIdleUs = 3000000;  // give the drive back to the PC this long after the last file request
constexpr uint32_t kExecBusyWaitMs = 1000;

// ---- the drive, held across a run of file requests ----

std::unique_ptr<storage::Access> g_files;
std::atomic<FileListener> g_file_listener{nullptr};
int64_t g_files_last = 0;

// The .part file being written, kept open across file.write requests: opening and closing it for each chunk rewrites
// the FAT and the folder entry every time, which costs more than the data. Closed by commit, by a write to another
// file, and with the drive (files_tick). A plain file descriptor, not a FILE: stdio's small buffer would hand FAT the
// chunk in pieces, and each piece rewrites a whole flash sector.
int g_part = -1;
std::string g_part_path;
long g_part_size = 0;

int close_part() {
    if (g_part < 0) return 0;
    flash_pause::Scope pause;
    const int rc = close(g_part);
    g_part = -1;
    g_part_path.clear();
    return rc;
}

bool hold_files(Reply& r) {
    g_files_last = esp_timer_get_time();
    if (g_files && g_files->ok()) return true;
    g_files.reset(new storage::Access(storage::Access::kBorrow, 3000));
    if (!g_files->ok()) {
        g_files.reset();
        r.fail("the drive is not available (busy, or not mounted)");
        return false;
    }
    return true;
}

// A path from the request (its "path", or another key), under the drive, or a failed reply.
bool full_path(const engine::Value& req, std::string& out, Reply& r, bool allow_root = false, const char* key = "path") {
    std::string p = req[key].as_string();
    while (!p.empty() && p[0] == '/') p.erase(0, 1);
    while (!p.empty() && p.back() == '/') p.pop_back();
    if (p.empty() && !allow_root) {
        r.fail("no path");
        return false;
    }
    if (p.size() > 200 || p.find('\\') != std::string::npos || p.find(':') != std::string::npos) {
        r.fail("bad path");
        return false;
    }
    size_t start = 0;
    while (start <= p.size()) {
        size_t end = p.find('/', start);
        if (end == std::string::npos) end = p.size();
        const std::string part = p.substr(start, end - start);
        if (part == ".." || part == "." || (part.empty() && !p.empty())) {
            r.fail("bad path: " + p);
            return false;
        }
        start = end + 1;
    }
    out = std::string(storage::base_path()) + (p.empty() ? "" : "/" + p);
    return true;
}

bool fail_errno(Reply& r, const char* what, const std::string& path) {
    const int e = errno;
    std::string rel = path.substr(std::strlen(storage::base_path()));
    r.fail(std::string(what) + " " + (rel.empty() ? "/" : rel) + ": " + (e == ENOENT ? "no such file" : strerror(e)));
    return false;
}

void make_parents(const std::string& full) {
    const size_t base = std::strlen(storage::base_path()) + 1;
    for (size_t i = full.find('/', base); i != std::string::npos; i = full.find('/', i + 1)) {
        const std::string dir = full.substr(0, i);
        mkdir(dir.c_str(), 0775);  // EEXIST is fine; a real failure shows when the file is opened
    }
}

long file_size(const std::string& full) {
    struct stat st;
    return stat(full.c_str(), &st) == 0 ? static_cast<long>(st.st_size) : -1;
}

// ---- handlers ----

void cmd_hello(const engine::Value&, Reply& r) {
    const esp_app_desc_t* app = esp_app_get_description();
    r.key("fw").str(app->version);
    r.key("built").str(app->date);
    r.key("proto").integer(kProtocol);
    r.key("max_frame").integer(static_cast<int64_t>(kMaxFrame));
    r.key("chunk").integer(static_cast<int64_t>(kChunk));
    r.key("mtu").integer(ble::mtu());
    r.key("transport").str("ble");
    r.key("name").str(ble::name());
    r.key("hw").str(NERF_IS_DEVKIT ? "devkit" : "rev_b");
}

void cmd_status(const engine::Value&, Reply& r) {
    std::string json;
    hwtest::JsonWriter w(json);
    hwtest::write_status(w);
    engine::Value v;
    engine::ParseError pe;
    if (!engine::parse_json(json, v, &pe)) {
        r.fail("status is not valid JSON: " + pe.to_string());
        return;
    }
    r.key("status").value(v);
}

class StringSink : public hwtest::Sink {
public:
    void write(const char* data, size_t len) override {
        const size_t room = kExecTextMax - text.size();
        if (len > room) {
            truncated = true;
            len = room;
        }
        text.append(data, len);
    }
    std::string text;
    bool truncated = false;
};

void cmd_exec(const engine::Value& req, Reply& r) {
    const std::string& line = req["line"].as_string();
    if (line.empty() || line.size() > 255) {
        r.fail("line must be 1 to 255 characters");
        return;
    }
    StringSink sink;
    const hwtest::Result res = hwtest::exec(line.c_str(), sink, kExecBusyWaitMs);
    r.key("result").str(hwtest::to_string(res));
    r.key("text").str(sink.text);
    r.key("truncated").boolean(sink.truncated);
}

void cmd_file_list(const engine::Value& req, Reply& r) {
    std::string dir;
    if (!full_path(req, dir, r, true) || !hold_files(r)) return;
    DIR* d = opendir(dir.c_str());
    if (!d) {
        fail_errno(r, "list", dir);
        return;
    }
    struct Entry {
        std::string name;
        long size;
        bool dir;
    };
    std::vector<Entry> entries;
    while (dirent* e = readdir(d)) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        const std::string full = dir + "/" + e->d_name;
        struct stat st;
        const bool ok = stat(full.c_str(), &st) == 0;
        entries.push_back({e->d_name, ok ? static_cast<long>(st.st_size) : 0, ok && S_ISDIR(st.st_mode)});
        if (entries.size() >= 100) break;
    }
    closedir(d);
    Writer& w = r.key("entries");
    w.array(static_cast<uint32_t>(entries.size()));
    for (const auto& e : entries) {
        w.map(3).str("name").str(e.name).str("size").integer(e.size).str("dir").boolean(e.dir);
    }
}

void cmd_file_read(const engine::Value& req, Reply& r) {
    std::string full;
    if (!full_path(req, full, r) || !hold_files(r)) return;
    const double at_d = req["at"].as_number(0);
    const double len_d = req["len"].as_number(static_cast<double>(kChunk));
    if (at_d < 0 || len_d < 0) {
        r.fail("at and len must not be negative");
        return;
    }
    const long at = static_cast<long>(at_d);
    const size_t len = std::min(static_cast<size_t>(len_d), kChunk);
    FILE* f = fopen(full.c_str(), "rb");
    if (!f) {
        fail_errno(r, "read", full);
        return;
    }
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    std::string data;
    if (at < size) {
        fseek(f, at, SEEK_SET);
        data.resize(std::min(len, static_cast<size_t>(size - at)));
        data.resize(fread(&data[0], 1, data.size(), f));
    }
    fclose(f);
    r.key("data").bin(data.data(), data.size());
    r.key("size").integer(size);
    r.key("eof").boolean(at + static_cast<long>(data.size()) >= size);
}

void cmd_file_write(const engine::Value& req, Reply& r) {
    const int64_t t0 = esp_timer_get_time();
    std::string full;
    if (!full_path(req, full, r) || !hold_files(r)) return;
    const engine::Value* data = req.find("data");
    if (!data || !data->is_string()) {
        r.fail("no data");
        return;
    }
    if (data->as_string().size() > kChunk) {
        r.fail("data larger than the chunk size");
        return;
    }
    const long at = static_cast<long>(req["at"].as_number(-1));
    const std::string part = full + ".part";
    const bool same = g_part >= 0 && g_part_path == part;
    if (at == 0) {
        close_part();
        make_parents(full);
        flash_pause::Scope pause;
        g_part = open(part.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0664);
        if (g_part < 0) {
            fail_errno(r, "write", part);
            return;
        }
        g_part_path = part;
        g_part_size = 0;
    } else if (!same || g_part_size != at) {
        if (!same) close_part();
        const long have = same ? g_part_size : file_size(part);
        if (have != at) {
            close_part();
            r.fail("write at " + std::to_string(at) + ", but " + full.substr(std::strlen(storage::base_path())) +
                   ".part has " + std::to_string(have < 0 ? 0 : have) + " bytes: start again at 0");
            return;
        }
        flash_pause::Scope pause;
        g_part = open(part.c_str(), O_WRONLY | O_APPEND);
        if (g_part < 0) {
            fail_errno(r, "write", part);
            return;
        }
        g_part_path = part;
        g_part_size = have;
    }
    const std::string& d = data->as_string();
    ssize_t wrote;
    {
        flash_pause::Scope pause;
        wrote = write(g_part, d.data(), d.size());
    }
    if (wrote != static_cast<ssize_t>(d.size())) {
        const int e = errno;
        close_part();
        errno = e ? e : EIO;
        fail_errno(r, "write", part);
        return;
    }
    g_part_size += static_cast<long>(wrote);
    r.key("size").integer(g_part_size);
    r.key("board_ms").integer((esp_timer_get_time() - t0) / 1000);  // time on the board, for tuning
}

// Tell the listener a file changed. full is under storage::base_path().
void notify_changed(const std::string& full) {
    FileListener l = g_file_listener.load();
    if (!l) return;
    size_t base = std::strlen(storage::base_path());
    while (base < full.size() && full[base] == '/') ++base;
    l(full.c_str() + base);
}

void cmd_file_commit(const engine::Value& req, Reply& r) {
    std::string full;
    if (!full_path(req, full, r) || !hold_files(r)) return;
    const std::string part = full + ".part";
    if (g_part >= 0 && g_part_path == part && close_part() != 0) {
        fail_errno(r, "commit", part);
        return;
    }
    FILE* f = fopen(part.c_str(), "rb");
    if (!f) {
        fail_errno(r, "commit", part);
        return;
    }
    uint32_t crc = 0;
    long size = 0;
    static uint8_t buf[1024];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
        crc = crc32(buf, n, crc);
        size += static_cast<long>(n);
    }
    fclose(f);
    const long want_size = static_cast<long>(req["size"].as_number(-1));
    const uint32_t want_crc = static_cast<uint32_t>(req["crc32"].as_number(-1));
    if (size != want_size || crc != want_crc) {
        char msg[128];
        snprintf(msg, sizeof msg, "check failed: %ld bytes, CRC %08lx (expected %ld, %08lx); the old file is kept", size,
                 (unsigned long)crc, want_size, (unsigned long)want_crc);
        r.fail(msg);
        return;
    }
    {
        flash_pause::Scope pause;
        unlink(full.c_str());  // FAT cannot rename onto an existing file
        if (rename(part.c_str(), full.c_str()) != 0) {
            fail_errno(r, "rename", part);
            return;
        }
    }
    ESP_LOGI(TAG, "wrote %s (%ld bytes)", full.c_str(), size);
    r.key("size").integer(size);
    notify_changed(full);
}

void cmd_file_delete(const engine::Value& req, Reply& r) {
    std::string full;
    if (!full_path(req, full, r) || !hold_files(r)) return;
    if (g_part >= 0 && (g_part_path == full || g_part_path.compare(0, full.size() + 1, full + "/") == 0)) close_part();
    bool removed;
    int e = 0;
    {
        flash_pause::Scope pause;
        removed = unlink(full.c_str()) == 0 || rmdir(full.c_str()) == 0;
        if (!removed) e = errno;
    }
    if (!removed) {
        errno = e;
        fail_errno(r, "delete", full);
        return;
    }
    notify_changed(full);
}

// file.rename {path, to}: a file or folder to a new name, in the same folder or another (made if needed). Refuses to
// replace anything, so a slip cannot lose a file.
void cmd_file_rename(const engine::Value& req, Reply& r) {
    std::string from, to;
    if (!full_path(req, from, r) || !full_path(req, to, r, false, "to") || !hold_files(r)) return;
    struct stat st;
    if (stat(from.c_str(), &st) != 0) {
        fail_errno(r, "rename", from);
        return;
    }
    if (stat(to.c_str(), &st) == 0) {
        r.fail("rename: " + to.substr(std::strlen(storage::base_path())) + " already exists");
        return;
    }
    const auto inside = [](const std::string& path, const std::string& dir) {
        return path == dir || path.compare(0, dir.size() + 1, dir + "/") == 0;
    };
    if (g_part >= 0 && (inside(g_part_path, from) || inside(g_part_path, to))) close_part();
    make_parents(to);
    int rc, e = 0;
    {
        flash_pause::Scope pause;
        rc = rename(from.c_str(), to.c_str());
        if (rc != 0) e = errno;
    }
    if (rc != 0) {
        errno = e;
        fail_errno(r, "rename", from);
        return;
    }
    ESP_LOGI(TAG, "renamed %s to %s", from.c_str(), to.c_str());
    notify_changed(from);
    notify_changed(to);
}

// file.stat {path}: the size and CRC-32 of a file, so a page can leave out a file the board already has unchanged.
// Fails with "no such file" if it is not there.
void cmd_file_stat(const engine::Value& req, Reply& r) {
    std::string full;
    if (!full_path(req, full, r) || !hold_files(r)) return;
    if (g_part >= 0 && g_part_path == full + ".part") close_part();
    struct stat st;
    if (stat(full.c_str(), &st) != 0) {
        fail_errno(r, "stat", full);
        return;
    }
    if (S_ISDIR(st.st_mode)) {
        r.key("size").integer(0);
        r.key("dir").boolean(true);
        return;
    }
    FILE* f = fopen(full.c_str(), "rb");
    if (!f) {
        fail_errno(r, "stat", full);
        return;
    }
    uint32_t crc = 0;
    long size = 0;
    static uint8_t buf[2048];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
        crc = crc32(buf, n, crc);
        size += static_cast<long>(n);
    }
    fclose(f);
    r.key("size").integer(size);
    r.key("crc32").integer(crc);
}

void cmd_reboot(const engine::Value&, Reply&) { reboot_after_reply(); }

}  // namespace

void files_tick(bool force) {
    if (!g_files) return;
    if (force || esp_timer_get_time() - g_files_last > kFilesIdleUs) {
        close_part();
        g_files.reset();  // gives the drive back to the PC, if it had it
        ESP_LOGD(TAG, "drive released");
    }
}

bool files_open() { return g_files != nullptr; }

bool files_active() { return g_files != nullptr && esp_timer_get_time() - g_files_last < 300000; }

void set_file_listener(FileListener listener) { g_file_listener = listener; }

void add_commands(Server& s) {
    s.add("hello", cmd_hello);
    s.add("status", cmd_status);
    s.add("exec", cmd_exec);
    s.add("file.list", cmd_file_list);
    s.add("file.read", cmd_file_read);
    s.add("file.write", cmd_file_write);
    s.add("file.commit", cmd_file_commit);
    s.add("file.delete", cmd_file_delete);
    s.add("file.rename", cmd_file_rename);
    s.add("file.stat", cmd_file_stat);
    s.add("reboot", cmd_reboot);
}

}  // namespace nerf_link

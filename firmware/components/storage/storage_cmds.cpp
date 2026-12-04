// fs.* hardware test commands and the "storage" status.
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "esp_timer.h"
#include "nerf_core/flash_pause.h"
#include "nerf_core/hwtest.h"
#include "nerf_core/json.h"
#include "storage/storage.h"
#include "storage_internal.h"

namespace storage::detail {
namespace {

using hwtest::Context;
using hwtest::Result;

constexpr size_t kPathMax = 160;

Result no_drive(Context& c) {
    if (owner() == Owner::Pc)
        c.printf("the PC has the drive: eject it on the PC, or run `usb.drive fw`\n");
    else
        c.printf("the drive is not mounted\n");
    return Result::Fail;
}

bool path_arg(Context& c, int i, char* out, const char* def = nullptr) {
    const char* rel = c.arg(i, def);
    if (!rel) {
        c.printf("missing path\n");
        return false;
    }
    if (!make_path(rel, out, kPathMax)) {
        c.printf("bad path '%s'\n", rel);
        return false;
    }
    return true;
}

Result cmd_ls(Context& c) {
    char path[kPathMax];
    if (!path_arg(c, 1, path, "")) return Result::Fail;
    Access a;
    if (!a.ok()) return no_drive(c);
    DIR* d = opendir(path);
    if (!d) {
        c.printf("cannot open %s: %s\n", path, strerror(errno));
        return Result::Fail;
    }
    int n = 0;
    std::string full;
    while (struct dirent* e = readdir(d)) {
        full.assign(path).append("/").append(e->d_name);
        struct stat st = {};
        stat(full.c_str(), &st);
        if (S_ISDIR(st.st_mode))
            c.printf("  %10s  %s/\n", "<dir>", e->d_name);
        else
            c.printf("  %10ld  %s\n", static_cast<long>(st.st_size), e->d_name);
        ++n;
    }
    closedir(d);
    c.printf("%d entries in %s\n", n, path);
    return Result::Pass;
}

Result cmd_df(Context& c) {
    Space s = space();
    Owner o = owner();
    c.printf("owner %s, %u KB free of %u KB (partition %u KB, %u-byte sectors)%s\n", owner_name(o),
             static_cast<unsigned>(s.free / 1024), static_cast<unsigned>(s.total / 1024),
             static_cast<unsigned>(s.partition / 1024), static_cast<unsigned>(s.sector),
             s.formatted_at_boot ? ", formatted at this boot" : "");
    if (o == Owner::Pc) c.printf("(figures from before the PC took the drive)\n");
    return o == Owner::None ? Result::Fail : Result::Pass;
}

Result cmd_cat(Context& c) {
    char path[kPathMax];
    if (!path_arg(c, 1, path)) return Result::Fail;
    long max = c.arg_int(2, 16384);
    Access a;
    if (!a.ok()) return no_drive(c);
    FILE* f = fopen(path, "rb");
    if (!f) {
        c.printf("cannot open %s: %s\n", path, strerror(errno));
        return Result::Fail;
    }
    char buf[256];
    long total = 0;
    size_t n;
    bool last_nl = true;
    while (total < max && (n = fread(buf, 1, sizeof buf, f)) > 0) {
        if (total + static_cast<long>(n) > max) n = static_cast<size_t>(max - total);
        c.write(buf, n);
        last_nl = buf[n - 1] == '\n';
        total += static_cast<long>(n);
    }
    bool more = fread(buf, 1, 1, f) == 1;
    fclose(f);
    if (!last_nl) c.printf("\n");
    if (more) c.printf("(stopped after %ld bytes; `fs.cat <path> <max>` for more)\n", max);
    return Result::Pass;
}

Result cmd_write(Context& c) {
    char path[kPathMax];
    if (!path_arg(c, 1, path)) return Result::Fail;
    std::string text;
    for (int i = 2; i <= c.nargs(); ++i) {
        if (i > 2) text += ' ';
        text += c.arg(i);
    }
    text += "\r\n";
    Access a(Access::kBorrow);
    if (!a.ok()) return no_drive(c);
    size_t wrote = 0;
    int err = 0;
    {
        flash_pause::Scope pause;
        FILE* f = fopen(path, "wb");
        if (!f) {
            err = errno;
        } else {
            wrote = fwrite(text.data(), 1, text.size(), f);
            if (fclose(f) != 0 && !err) err = errno;
        }
    }
    refresh_space();
    if (err || wrote != text.size()) {
        c.printf("write %s failed: %s\n", path, strerror(err ? err : EIO));
        return Result::Fail;
    }
    c.printf("wrote %u bytes to %s\n", static_cast<unsigned>(wrote), path);
    return Result::Pass;
}

Result cmd_rm(Context& c) {
    char path[kPathMax];
    if (!path_arg(c, 1, path)) return Result::Fail;
    if (strcmp(path, base_path()) == 0) {
        c.printf("will not remove the drive's root\n");
        return Result::Fail;
    }
    Access a(Access::kBorrow);
    if (!a.ok()) return no_drive(c);
    struct stat st;
    if (stat(path, &st) != 0) {
        c.printf("%s: %s\n", path, strerror(errno));
        return Result::Fail;
    }
    int r;
    {
        flash_pause::Scope pause;
        r = S_ISDIR(st.st_mode) ? rmdir(path) : unlink(path);
    }
    refresh_space();
    if (r != 0) {
        c.printf("cannot remove %s: %s%s\n", path, strerror(errno), S_ISDIR(st.st_mode) ? " (folders must be empty)" : "");
        return Result::Fail;
    }
    c.printf("removed %s\n", path);
    return Result::Pass;
}

Result cmd_format(Context& c) {
    c.printf("formatting the drive: every file is erased...\n");
    int64_t t0 = esp_timer_get_time();
    esp_err_t err = format();
    if (err != ESP_OK) {
        c.printf("format failed: %s\n", esp_err_to_name(err));
        return Result::Fail;
    }
    Space s = space();
    c.printf("formatted in %lld ms: %u KB free\n", (esp_timer_get_time() - t0) / 1000,
             static_cast<unsigned>(s.free / 1024));
    return Result::Pass;
}

// Writes a temporary file, reads it back and checks it, then deletes it. Reports the speed.
Result cmd_bench(Context& c) {
    long kb = c.arg_int(1, 256);
    if (kb < 4 || kb > 4096) {
        c.printf("size must be 4..4096 KB\n");
        return Result::Fail;
    }
    const char* force = c.arg(2, "");
    if (owner() == Owner::Pc && strcmp(force, "force") != 0) {
        c.printf("the PC has the drive; `fs.bench <kb> force` takes it for the test\n");
        return Result::Skip;
    }
    Space before = space();
    if (before.free < static_cast<uint32_t>(kb + 64) * 1024) {
        c.printf("not enough free space for %ld KB\n", kb);
        return Result::Skip;
    }
    constexpr size_t kChunk = 4096;
    uint32_t* buf = static_cast<uint32_t*>(malloc(kChunk));
    if (!buf) return Result::Fail;
    char path[kPathMax];
    make_path("system/bench.tmp", path, sizeof path);

    Access a(Access::kBorrow);
    if (!a.ok()) {
        free(buf);
        return no_drive(c);
    }
    Result result = Result::Pass;
    const long chunks = kb * 1024 / static_cast<long>(kChunk);
    int64_t t_write = 0, t_read = 0;
    {
        flash_pause::Scope pause;
        FILE* f = fopen(path, "wb");
        if (!f) {
            c.printf("cannot create %s: %s\n", path, strerror(errno));
            result = Result::Fail;
        } else {
            int64_t t0 = esp_timer_get_time();
            for (long i = 0; i < chunks && result == Result::Pass; ++i) {
                for (size_t w = 0; w < kChunk / 4; ++w) buf[w] = static_cast<uint32_t>(i * 1031 + w) * 2654435761u;
                if (fwrite(buf, 1, kChunk, f) != kChunk) result = Result::Fail;
            }
            fflush(f);
            fsync(fileno(f));
            if (fclose(f) != 0) result = Result::Fail;
            t_write = esp_timer_get_time() - t0;
            if (result != Result::Pass) c.printf("write failed: %s\n", strerror(errno));
        }
        if (result == Result::Pass) {
            f = fopen(path, "rb");
            int64_t t0 = esp_timer_get_time();
            for (long i = 0; f && i < chunks && result == Result::Pass; ++i) {
                if (fread(buf, 1, kChunk, f) != kChunk) {
                    result = Result::Fail;
                    break;
                }
                for (size_t w = 0; w < kChunk / 4; ++w) {
                    if (buf[w] != static_cast<uint32_t>(i * 1031 + w) * 2654435761u) {
                        c.printf("read back differs at %ld\n", i * static_cast<long>(kChunk) + static_cast<long>(w) * 4);
                        result = Result::Fail;
                        break;
                    }
                }
            }
            t_read = esp_timer_get_time() - t0;
            if (!f) result = Result::Fail;
            if (f) fclose(f);
        }
        unlink(path);
    }
    free(buf);
    refresh_space();
    if (result == Result::Pass) {
        c.printf("%ld KB: write %lld KB/s (%lld ms), read %lld KB/s (%lld ms)\n", kb,
                 t_write > 0 ? kb * 1000000LL / t_write : 0LL, t_write / 1000,
                 t_read > 0 ? kb * 1000000LL / t_read : 0LL, t_read / 1000);
    }
    return result;
}

void status(hwtest::JsonWriter& w) {
    Space s = space();
    Owner o = owner();
    w.begin_object()
        .kv("mounted", o == Owner::App)
        .kv("owner", owner_name(o))
        .kv("total", static_cast<unsigned long>(s.total))
        .kv("free", static_cast<unsigned long>(s.free))
        .kv("sector", static_cast<unsigned long>(s.sector))
        .kv("formatted_at_boot", s.formatted_at_boot)
        .end_object();
}

}  // namespace

void register_commands() {
    using hwtest::kAuto;
    using hwtest::kDestructive;
    using hwtest::kNone;
    hwtest::add({"fs.ls", "[path]", "List a folder on the drive", cmd_ls, kNone});
    hwtest::add({"fs.df", "", "Drive owner, size and free space", cmd_df, kAuto});
    hwtest::add({"fs.cat", "<path> [max]", "Print a file (first 16 KB unless max is given)", cmd_cat, kNone});
    hwtest::add({"fs.write", "<path> <text...>", "Write text to a file (replaces it)", cmd_write, kDestructive});
    hwtest::add({"fs.rm", "<path>", "Delete a file or an empty folder", cmd_rm, kDestructive});
    hwtest::add({"fs.format", "", "Erase the drive and create the folders again", cmd_format, kDestructive});
    hwtest::add({"fs.bench", "[kb] [force]", "Write, read back and delete a temp file; KB/s", cmd_bench, kAuto});
    hwtest::add_status("storage", status);
}

}  // namespace storage::detail

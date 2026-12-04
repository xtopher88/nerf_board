// The USB drive's FAT volume and who owns it (the firmware or the PC). See storage.h and components/usbdev/README.md.
//
// The volume is mounted with the low-level FatFs and VFS calls rather than esp_vfs_fat_spiflash_mount_rw_wl(),
// because it is unmounted and mounted again each time the PC takes it and gives it back, while the wear-levelling
// handle stays open for the PC's block reads and writes.
#include "storage/storage.h"

#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "diskio_impl.h"
#include "diskio_wl.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "ff.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nerf_core/flash_pause.h"
#include "spi_flash_mmap.h"
#include "storage_internal.h"
#include "wear_levelling.h"

namespace storage {
namespace {

const char* TAG = "storage";
constexpr const char* kBase = "/data";
constexpr const char* kPartitionLabel = "storage";
constexpr const char* kVolumeLabel = "NERF";
constexpr size_t kMaxFiles = 8;
constexpr int kMaxHooks = 8;
constexpr long kLogMaxBytes = 64 * 1024;
// FAT cluster size. 4 KB clusters, aligned to the 4 KB flash sectors, let a PC write a whole cluster with one erase.
constexpr uint32_t kClusterBytes = 4096;

struct Mutex {
    StaticSemaphore_t buf;
    SemaphoreHandle_t h;
    Mutex() { h = xSemaphoreCreateMutexStatic(&buf); }
};
Mutex g_mx;  // ownership, Access count, mount and unmount
Mutex g_io;  // the PC's block I/O against ownership changes (taken inside g_mx, never the other way round)

struct Lock {
    SemaphoreHandle_t h;
    explicit Lock(Mutex& m) : h(m.h) { xSemaphoreTake(h, portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(h); }
};

wl_handle_t g_wl = WL_INVALID_HANDLE;
BYTE g_pdrv = 0xFF;
char g_drv[3] = {'0', ':', 0};
uint32_t g_sector = 0;
uint32_t g_sectors = 0;
uint32_t g_partition_size = 0;

std::atomic<Owner> g_owner{Owner::None};
int g_users = 0;              // live Access objects (g_mx)
bool g_borrowed = false;      // an Access(kBorrow) took the drive from the PC and must give it back (g_mx)
bool g_give_pending = false;  // host::give() is waiting for g_users to reach 0 (g_mx)
thread_local int t_depth = 0; // Access objects held by this task

std::atomic<uint32_t> g_total{0};
std::atomic<uint32_t> g_free{0};
std::atomic<bool> g_formatted_at_boot{false};

ReloadHook g_hooks[kMaxHooks];
std::atomic<int> g_nhooks{0};
std::atomic<host::OwnerListener> g_listener{nullptr};

int64_t now_us() { return esp_timer_get_time(); }

TickType_t ticks_until(int64_t deadline_us) {
    int64_t left = deadline_us - now_us();
    if (left <= 0) return 0;
    return pdMS_TO_TICKS(left / 1000) + 1;
}

// Called with g_mx held.
void set_owner(Owner o) {
    {
        Lock io(g_io);
        g_owner = o;
    }
    host::OwnerListener fn = g_listener.load();
    if (fn) fn(o);
}

void update_space_locked() {
    uint64_t total = 0, free = 0;
    if (g_owner == Owner::App && esp_vfs_fat_info(kBase, &total, &free) == ESP_OK) {
        g_total = static_cast<uint32_t>(total);
        g_free = static_cast<uint32_t>(free);
    }
}

// ---- FAT volume ----

FRESULT make_filesystem() {
    const size_t work_size = 4096;
    void* work = malloc(work_size);
    if (!work) return FR_NOT_ENOUGH_CORE;
    MKFS_PARM opt = {};
    opt.fmt = FM_ANY | FM_SFD;  // no partition table, like a floppy; FatFs picks FAT12 or FAT16 from the size
    opt.n_fat = 2;
    opt.align = SPI_FLASH_SEC_SIZE / g_sector;  // data area starts on a flash sector
    opt.n_root = 0;                             // default root directory size
    opt.au_size = kClusterBytes;
    FRESULT fr;
    {
        flash_pause::Scope pause;
        fr = f_mkfs(g_drv, &opt, work, work_size);
    }
    free(work);
    return fr;
}

const char kReadme[] =
    "NERF drive\r\n"
    "==========\r\n"
    "\r\n"
    "This drive is the blaster's storage. Copy files here from the PC.\r\n"
    "\r\n"
    "  config.json   board settings: LED type and count, volume, active profile\r\n"
    "  profiles/     one folder per profile: profile.json, its sounds (.wav), scripts (.lua)\r\n"
    "  sounds/       sounds any profile can use\r\n"
    "  system/       firmware updates and the log\r\n"
    "\r\n"
    "When you stop copying, the board takes the drive for a moment to reload its files, then\r\n"
    "gives it back: the drive may disappear from the PC for a second. Ejecting the drive does\r\n"
    "the same at once.\r\n"
    "\r\n"
    "Firmware update: copy firmware.bin into system/. The board checks it, installs it,\r\n"
    "deletes it and restarts. If a new firmware does not start properly, the board goes back\r\n"
    "to the old one.\r\n"
    "\r\n"
    "Problems are written to system/log.txt.\r\n";

// Create profiles/, sounds/ and system/ (with README.txt) if system/ is missing: after a format here or on a PC.
void ensure_layout() {
    char path[64];
    struct stat st;
    snprintf(path, sizeof path, "%s/system", kBase);
    if (stat(path, &st) == 0) return;
    flash_pause::Scope pause;
    static const char* const kDirs[] = {"profiles", "sounds", "system"};
    for (const char* d : kDirs) {
        snprintf(path, sizeof path, "%s/%s", kBase, d);
        if (mkdir(path, 0775) != 0 && errno != EEXIST) ESP_LOGW(TAG, "mkdir %s: %s", path, strerror(errno));
    }
    snprintf(path, sizeof path, "%s/system/README.txt", kBase);
    FILE* f = fopen(path, "wb");
    if (f) {
        fwrite(kReadme, 1, sizeof kReadme - 1, f);
        fclose(f);
    }
    ESP_LOGI(TAG, "drive layout created");
}

void set_label() {
#if FF_USE_LABEL
    char label[16];
    snprintf(label, sizeof label, "%s%s", g_drv, kVolumeLabel);
    flash_pause::Scope pause;
    FRESULT fr = f_setlabel(label);
    if (fr != FR_OK) ESP_LOGW(TAG, "f_setlabel: %d", fr);
#endif
}

void vfs_detach() {
    f_mount(nullptr, g_drv, 0);
    esp_vfs_fat_unregister_path(kBase);
}

// Register /data and mount. With allow_format, an unreadable volume is formatted. Called with g_mx held.
esp_err_t mount_fat(bool allow_format, bool* formatted) {
    esp_vfs_fat_conf_t conf = {};
    conf.base_path = kBase;
    conf.fat_drive = g_drv;
    conf.max_files = kMaxFiles;
    FATFS* fs = nullptr;
    esp_err_t err = esp_vfs_fat_register(&conf, &fs);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_vfs_fat_register: %s", esp_err_to_name(err));
        return err;
    }
    FRESULT fr = f_mount(fs, g_drv, 1);
    if (fr == FR_NO_FILESYSTEM && allow_format) {
        ESP_LOGW(TAG, "no readable FAT volume: formatting");
        fr = make_filesystem();
        if (fr == FR_OK) fr = f_mount(fs, g_drv, 1);
        if (fr == FR_OK) {
            set_label();
            if (formatted) *formatted = true;
        }
    }
    if (fr != FR_OK) {
        ESP_LOGE(TAG, "f_mount: FatFs error %d", fr);
        vfs_detach();
        return ESP_FAIL;
    }
    return ESP_OK;
}

// The firmware takes the volume (from the PC or from nobody). Called with g_mx held.
esp_err_t take_locked() {
    if (g_owner == Owner::App) return ESP_OK;
    set_owner(Owner::None);  // the PC now sees "no medium"
    bool formatted = false;
    esp_err_t err = mount_fat(true, &formatted);
    if (err != ESP_OK) return err;
    set_owner(Owner::App);
    ensure_layout();
    update_space_locked();
    return ESP_OK;
}

// Give the volume to the PC. Called with g_mx held and g_users == 0.
void give_locked() {
    if (g_owner == Owner::App) vfs_detach();
    set_owner(Owner::Pc);
}

void run_hooks(const char* reason) {
    int n = g_nhooks.load();
    for (int i = 0; i < n; ++i) g_hooks[i](reason);
}

// Wait (with g_mx free) until no Access is held, then return with g_mx held. false on timeout (g_mx not held).
bool lock_exclusive(int64_t deadline_us) {
    for (;;) {
        xSemaphoreTake(g_mx.h, portMAX_DELAY);
        if (g_users == 0) {
            g_give_pending = false;
            return true;
        }
        g_give_pending = true;  // new Access objects wait, so the count can reach 0
        xSemaphoreGive(g_mx.h);
        if (now_us() >= deadline_us) {
            Lock l(g_mx);
            g_give_pending = false;
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

}  // namespace

// ---- public ----

const char* base_path() { return kBase; }
Owner owner() { return g_owner.load(); }

const char* owner_name(Owner o) {
    switch (o) {
        case Owner::App: return "app";
        case Owner::Pc: return "pc";
        default: return "none";
    }
}

esp_err_t init() {
    static bool done = false;
    if (done) return g_owner == Owner::None ? ESP_FAIL : ESP_OK;
    done = true;
    detail::register_commands();  // fs.df and status work even when the volume does not

    const esp_partition_t* part =
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, kPartitionLabel);
    ESP_RETURN_ON_FALSE(part, ESP_ERR_NOT_FOUND, TAG, "no '%s' partition", kPartitionLabel);
    g_partition_size = part->size;
    ESP_RETURN_ON_ERROR(wl_mount(part, &g_wl), TAG, "wl_mount");
    g_sector = wl_sector_size(g_wl);
    g_sectors = wl_size(g_wl) / g_sector;
    ESP_RETURN_ON_ERROR(ff_diskio_get_drive(&g_pdrv), TAG, "no free FatFs drive");
    ESP_RETURN_ON_ERROR(ff_diskio_register_wl_partition(g_pdrv, g_wl), TAG, "diskio");
    g_drv[0] = static_cast<char>('0' + g_pdrv);

    Lock l(g_mx);
    bool formatted = false;
    ESP_RETURN_ON_ERROR(mount_fat(true, &formatted), TAG, "mount");
    g_formatted_at_boot = formatted;
    set_owner(Owner::App);
    ensure_layout();
    update_space_locked();
    ESP_LOGI(TAG, "%s mounted: %u KB free of %u KB, %u-byte sectors%s", kBase, (unsigned)(g_free / 1024),
             (unsigned)(g_total / 1024), (unsigned)g_sector, formatted ? " (formatted now)" : "");
    return ESP_OK;
}

Access::Access(Mode mode, uint32_t wait_ms) {
    if (t_depth > 0) {  // nested in this task: the volume is already ours
        Lock l(g_mx);
        if (g_owner == Owner::App) {
            ++g_users;
            ++t_depth;
            ok_ = true;
        }
        return;
    }
    const int64_t deadline = now_us() + static_cast<int64_t>(wait_ms) * 1000;
    for (;;) {
        if (xSemaphoreTake(g_mx.h, ticks_until(deadline)) != pdTRUE) return;
        if (!g_give_pending) {
            Owner o = g_owner;
            if (o == Owner::Pc && mode == kBorrow) {
                ESP_LOGI(TAG, "borrowing the drive from the PC");
                if (take_locked() == ESP_OK) g_borrowed = true;
                o = g_owner;
            }
            if (o == Owner::App) {
                ++g_users;
                ++t_depth;
                ok_ = true;
            }
            xSemaphoreGive(g_mx.h);
            return;
        }
        xSemaphoreGive(g_mx.h);
        if (now_us() >= deadline) return;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

Access::~Access() {
    if (!ok_) return;
    Lock l(g_mx);
    --t_depth;
    if (--g_users == 0 && g_borrowed) {
        g_borrowed = false;
        update_space_locked();
        ESP_LOGI(TAG, "giving the drive back to the PC");
        give_locked();
    }
}

void add_reload_hook(ReloadHook hook) {
    Lock l(g_mx);
    int n = g_nhooks.load();
    if (n >= kMaxHooks) {
        ESP_LOGE(TAG, "too many reload hooks");
        return;
    }
    g_hooks[n] = hook;
    g_nhooks = n + 1;
}

void log(const char* fmt, ...) {
    char msg[192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    ESP_LOGI(TAG, "log.txt: %s", msg);

    Access a(Access::kBorrow, 3000);
    if (!a.ok()) {
        ESP_LOGW(TAG, "log.txt not written: drive not available");
        return;
    }
    flash_pause::Scope pause;
    char path[48], old[48];
    snprintf(path, sizeof path, "%s/system/log.txt", kBase);
    snprintf(old, sizeof old, "%s/system/log.old", kBase);
    struct stat st;
    if (stat(path, &st) == 0 && st.st_size > kLogMaxBytes) {
        unlink(old);
        rename(path, old);
    }
    FILE* f = fopen(path, "ab");
    if (!f) {
        char dir[32];
        snprintf(dir, sizeof dir, "%s/system", kBase);
        mkdir(dir, 0775);
        f = fopen(path, "ab");
    }
    if (!f) {
        ESP_LOGW(TAG, "cannot open %s: %s", path, strerror(errno));
        return;
    }
    int64_t ms = now_us() / 1000;
    fprintf(f, "[%lld.%03lld s] %s\r\n", ms / 1000, ms % 1000, msg);
    fclose(f);
    detail::refresh_space();
}

esp_err_t format() {
    if (g_wl == WL_INVALID_HANDLE) return ESP_ERR_INVALID_STATE;
    if (!lock_exclusive(now_us() + 5000 * 1000LL)) return ESP_ERR_TIMEOUT;
    const Owner was = g_owner;
    ESP_LOGW(TAG, "formatting the drive (owner was %s)", owner_name(was));
    set_owner(Owner::None);
    if (was == Owner::App) vfs_detach();
    esp_err_t err = mount_fat(false, nullptr);  // registers /data; fails harmlessly if the volume is unreadable
    if (err != ESP_OK) {
        esp_vfs_fat_conf_t conf = {};
        conf.base_path = kBase;
        conf.fat_drive = g_drv;
        conf.max_files = kMaxFiles;
        FATFS* fs = nullptr;
        err = esp_vfs_fat_register(&conf, &fs);
    }
    if (err == ESP_OK) {
        FRESULT fr = make_filesystem();
        if (fr == FR_OK) {
            vfs_detach();
            err = mount_fat(false, nullptr);
        } else {
            ESP_LOGE(TAG, "f_mkfs: FatFs error %d", fr);
            vfs_detach();
            err = ESP_FAIL;
        }
    }
    if (err == ESP_OK) {
        set_label();
        set_owner(Owner::App);
        ensure_layout();
        update_space_locked();
        if (was == Owner::Pc) give_locked();
    }
    xSemaphoreGive(g_mx.h);
    return err;
}

// ---- host ----

namespace host {

esp_err_t give(uint32_t wait_ms) {
    {
        Lock l(g_mx);
        if (g_owner == Owner::Pc) return ESP_OK;
        if (g_wl == WL_INVALID_HANDLE) return ESP_ERR_INVALID_STATE;
    }
    if (!lock_exclusive(now_us() + static_cast<int64_t>(wait_ms) * 1000)) return ESP_ERR_TIMEOUT;
    if (g_owner != Owner::Pc) {
        update_space_locked();
        give_locked();
        g_borrowed = false;
    }
    xSemaphoreGive(g_mx.h);
    return ESP_OK;
}

esp_err_t take(const char* reason, bool run_hooks_after) {
    esp_err_t err;
    {
        Lock l(g_mx);
        if (g_wl == WL_INVALID_HANDLE) return ESP_ERR_INVALID_STATE;
        if (run_hooks_after) g_borrowed = false;  // the PC is done: a borrow in progress keeps the drive
        err = take_locked();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "could not mount the drive after the PC (%s): %s", reason, esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "drive back from the PC (%s)", reason);
    if (run_hooks_after) run_hooks(reason);
    return ESP_OK;
}

uint32_t sector_size() { return g_sector; }
uint32_t sector_count() { return g_sectors; }

esp_err_t read(uint32_t lba, uint32_t offset, void* dst, size_t n) {
    Lock io(g_io);
    if (g_owner != Owner::Pc) return ESP_ERR_INVALID_STATE;
    uint64_t addr = static_cast<uint64_t>(lba) * g_sector + offset;
    if (addr + n > static_cast<uint64_t>(g_sectors) * g_sector) return ESP_ERR_INVALID_SIZE;
    return wl_read(g_wl, static_cast<size_t>(addr), dst, n);
}

esp_err_t write(uint32_t lba, uint32_t offset, const void* src, size_t n) {
    Lock io(g_io);
    if (g_owner != Owner::Pc) return ESP_ERR_INVALID_STATE;
    uint64_t addr = static_cast<uint64_t>(lba) * g_sector + offset;
    if (addr + n > static_cast<uint64_t>(g_sectors) * g_sector) return ESP_ERR_INVALID_SIZE;
    if (addr % g_sector != 0 || n % g_sector != 0) return ESP_ERR_INVALID_SIZE;  // whole sectors only
    flash_pause::ping();
    esp_err_t err = wl_erase_range(g_wl, static_cast<size_t>(addr), n);
    if (err == ESP_OK) err = wl_write(g_wl, static_cast<size_t>(addr), src, n);
    return err;
}

void set_owner_listener(OwnerListener fn) { g_listener = fn; }

}  // namespace host

// ---- detail ----

namespace detail {

Space space() {
    return Space{g_total.load(), g_free.load(), g_partition_size, g_sector, g_formatted_at_boot.load()};
}

void refresh_space() {
    Lock l(g_mx);
    update_space_locked();
}

bool make_path(const char* rel, char* out, size_t out_size) {
    if (!rel) rel = "";
    while (*rel == '/') ++rel;
    // Reject ".." as a path component.
    for (const char* p = rel; *p;) {
        const char* end = strchr(p, '/');
        size_t len = end ? static_cast<size_t>(end - p) : strlen(p);
        if (len == 2 && p[0] == '.' && p[1] == '.') return false;
        p += len;
        if (*p == '/') ++p;
    }
    int n = *rel ? snprintf(out, out_size, "%s/%s", kBase, rel) : snprintf(out, out_size, "%s", kBase);
    if (n <= 0 || static_cast<size_t>(n) >= out_size) return false;
    // Drop a trailing '/', which FatFs does not accept.
    size_t len = static_cast<size_t>(n);
    while (len > strlen(kBase) && out[len - 1] == '/') out[--len] = '\0';
    return true;
}

}  // namespace detail
}  // namespace storage

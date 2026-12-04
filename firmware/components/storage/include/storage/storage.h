// The USB drive's FAT volume: the `storage` partition, with wear levelling, mounted at /data.
//
// The volume has one owner at a time (firmware-plan.md section 4, "Sharing the drive"):
//   - App: the firmware has it mounted at /data.
//   - Pc:  the PC has it as a USB drive. The firmware cannot open files.
// FAT cannot have two writers, so they never have it at once. usbdev decides when the PC gets it and when it comes
// back; every other module just holds a storage::Access while it uses files.
#pragma once

#include <cstddef>
#include <cstdint>

#include "esp_err.h"

namespace storage {

// Mount the volume (format it and create the drive layout on first boot or if it is unreadable), and register the
// fs.* test commands and the "storage" status. Returns an error if the partition is missing or cannot be mounted.
esp_err_t init();

// "/data". Valid whether or not the volume is mounted.
const char* base_path();

enum class Owner : uint8_t {
    None,  // not available: init failed, or the owner is changing
    App,   // mounted at base_path() for the firmware
    Pc,    // a USB drive on the PC
};
Owner owner();
const char* owner_name(Owner o);  // "none", "app", "pc"
inline bool mounted() { return owner() == Owner::App; }

// Hold one while any file under base_path() is open. The drive is not handed to the PC while one exists.
// If the PC has the drive:
//   kNoBorrow  ok() is false. Reads wait until the PC is done (sounds already in RAM keep playing).
//   kBorrow    the firmware takes the drive for the lifetime of this object (the PC sees "no medium"), then gives
//              it back. For writes the user asked for (rule 3: web page or console writes).
// Nesting in one task is allowed. Wrap the actual writes in a flash_pause::Scope.
class Access {
public:
    enum Mode : uint8_t { kNoBorrow, kBorrow };
    explicit Access(Mode mode = kNoBorrow, uint32_t wait_ms = 2000);
    ~Access();
    Access(const Access&) = delete;
    Access& operator=(const Access&) = delete;
    bool ok() const { return ok_; }

private:
    bool ok_ = false;
};

// Append a line to system/log.txt with an uptime stamp (borrows the drive from the PC if needed; pauses sound and
// LEDs while writing). Keeps the file under 64 KB by moving it to system/log.old.
void log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

// Called after the PC is done with the drive (eject, unplug, idle after its last write, or a command), with the
// volume mounted for the firmware: reload config.json and profiles, look for system/firmware.bin. Runs in the
// usbdev task; keep it short. reason is "eject", "unplug", "idle" or "command".
using ReloadHook = void (*)(const char* reason);
void add_reload_hook(ReloadHook hook);

// Erase the volume and create the drive layout again. Destroys every file. Waits for Access holders.
esp_err_t format();

// ---- For usbdev: the PC's side of the drive ----
namespace host {

// Hand the volume to the PC: waits up to wait_ms for Access holders to finish, then unmounts it.
// ESP_ERR_TIMEOUT if they did not finish; ESP_ERR_INVALID_STATE if there is no volume.
esp_err_t give(uint32_t wait_ms);

// Take the volume back from the PC and mount it for the firmware. If run_hooks, the PC is done with it: the reload
// hooks run (and a borrow in progress will not give it back).
esp_err_t take(const char* reason, bool run_hooks);

// Block access while owner() == Pc. ESP_ERR_INVALID_STATE otherwise (tell the PC "no medium").
// write() pauses sound and LEDs (flash_pause::ping()).
uint32_t sector_size();
uint32_t sector_count();
esp_err_t read(uint32_t lba, uint32_t offset, void* dst, size_t n);
esp_err_t write(uint32_t lba, uint32_t offset, const void* src, size_t n);

// Called on every owner change, in the task that made it. Must be quick.
using OwnerListener = void (*)(Owner now);
void set_owner_listener(OwnerListener fn);

}  // namespace host
}  // namespace storage

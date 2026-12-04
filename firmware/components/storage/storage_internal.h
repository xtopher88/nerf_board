// Shared between storage.cpp (volume and ownership) and storage_cmds.cpp (fs.* commands, status).
#pragma once

#include <cstddef>
#include <cstdint>

#include "esp_err.h"

namespace storage::detail {

// Space figures, refreshed after each mount and firmware write; safe to read from any task.
struct Space {
    uint32_t total;      // bytes in the FAT volume
    uint32_t free;       // bytes free
    uint32_t partition;  // bytes in the flash partition (wear levelling takes some)
    uint32_t sector;     // FAT and USB drive sector size
    bool formatted_at_boot;
};
Space space();
void refresh_space();  // call with an Access held

// "/data/<rel>", rejecting ".." and empty components. rel may start with '/'. false if invalid or too long.
bool make_path(const char* rel, char* out, size_t out_size);

void register_commands();

}  // namespace storage::detail

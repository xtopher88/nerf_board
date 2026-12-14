// The config protocol on the board (firmware-plan.md section 10): the web page and tools/nerf_link.py connect over
// Bluetooth LE and send requests (hello, status, exec, file.*, reboot). See components/link/README.md.
#pragma once

#include "esp_err.h"

namespace nerf_link {

// Starts Bluetooth (NimBLE), the GATT service and the link task, and registers the link.* test commands and the
// "link" status. Call after storage::init(). On an error Bluetooth stays off and the rest of the firmware runs.
esp_err_t init();

// Called in the link task after a client writes (file.commit) or deletes a file, with its path from the drive's top
// as the request gave it ("config.json"). The reply waits for it: keep it short. One listener; main.cpp sets it, so
// the link does not depend on the modules that read the files.
using FileListener = void (*)(const char* path);
void set_file_listener(FileListener listener);

}  // namespace nerf_link

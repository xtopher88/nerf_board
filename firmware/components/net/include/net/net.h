// Wi-Fi setup (captive portal) and the hardware test web page. Bluetooth is left to the config protocol link.
//
// What it does (components/net/README.md has the details):
//   - With a saved network it joins it and serves the test page on the station IP and http://nerf.local/.
//   - With none, or when joining fails, it opens setup mode: the open Wi-Fi NERF-Setup-XXXX with a sign-in
//     page. Saving restarts the board, which then joins.
//   - Test commands net.status, net.scan, net.setup, net.off, net.on, net.forget, and the status key "net".
#pragma once

#include "esp_err.h"

namespace net {

// Registers the commands and status, prepares the Wi-Fi driver and starts the net task, which joins or opens
// setup mode in the background. Returns quickly. Call once, after nvs_flash_init(). On an error the radio never
// starts, the commands report the error, and the rest of the firmware is unaffected.
esp_err_t init();

}  // namespace net

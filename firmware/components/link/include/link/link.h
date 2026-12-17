// The config protocol on the board (firmware-plan.md section 10): the web page and tools/nerf_link.py connect over
// Bluetooth LE and send requests (hello, status, exec, file.*, reboot). See components/link/README.md.
#pragma once

#include <cstdint>
#include <functional>

#include "esp_err.h"
#include "link/server.h"

namespace nerf_link {

// Starts Bluetooth (NimBLE), the GATT service and the link task, and registers the link.* test commands and the
// "link" status. Call after storage::init(). On an error Bluetooth stays off and the rest of the firmware runs.
esp_err_t init();

// Called in the link task after a client writes (file.commit) or deletes a file, with its path from the drive's top
// as the request gave it ("config.json"). The reply waits for it: keep it short. One listener; main.cpp sets it, so
// the link does not depend on the modules that read the files.
using FileListener = void (*)(const char* path);
void set_file_listener(FileListener listener);

// ---- For modules the link does not know (main/player.cpp: engine.* and trace.stream) ----
// Adds a request. Its handler runs in the link task, as the link's own requests do. Call before init() (requests
// added later are taken in by the link task on its next turn).
void add_command(const char* op, Server::Handler handler);
// Called in the link task on each turn: about every 10 ms while it last returned true (it has something to send),
// every 250 ms otherwise, and once with connected false when the client goes (stop streaming then). now_ms is
// esp_timer time. Send events from it with send_event(). One pump.
using Pump = bool (*)(bool connected, int64_t now_ms);
void set_pump(Pump fn);
// Sends an event {"ev": ev, ...}: from the link task only (a request's handler, or the pump).
void send_event(const char* ev, const std::function<void(Reply&)>& fill);
// True while a client is sending or reading files (a file request in the last 300 ms): a stream should send less then.
bool files_busy();

}  // namespace nerf_link

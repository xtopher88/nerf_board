// Shared inside the link component: the transport (Bluetooth), the link task and the board's commands.
#pragma once

#include <cstddef>
#include <cstdint>

#include "esp_err.h"
#include "link/server.h"

namespace hwtest {
class JsonWriter;
}

namespace nerf_link {

// File data per file.read / file.write request. A frame holds it with room for the rest of the message.
constexpr size_t kChunk = 4096;  // one flash sector of the drive: whole-sector writes

// ---- link.cpp: the link task ----

// Bytes from the transport, from its own task. Never blocks; bytes that do not fit are dropped (the CRC catches it).
void on_rx(const uint8_t* p, size_t n);
// The client went away (from the transport's task): drop a part frame and close files.
void on_disconnect();
// Restart the board once the current reply has gone out.
void reboot_after_reply();

// ---- commands.cpp: the requests the board answers ----

void add_commands(Server& s);
// Called by the link task about 4 times a second and on disconnect: gives the drive back to the PC after a few
// seconds without file requests (force: now).
void files_tick(bool force);
bool files_open();
// True while files are being sent or read: a file request in the last 300 ms.
bool files_active();

// ---- ble.cpp: Bluetooth LE transport ----
namespace ble {

esp_err_t start();
// Sends bytes as notifications of up to MTU - 3 bytes. Blocks while the stack is out of buffers. False if no client
// is connected and subscribed, or it timed out.
bool send(const uint8_t* p, size_t n);
bool connected();
bool subscribed();
uint16_t mtu();
const char* name();  // "NERF-1A2B"
void status(hwtest::JsonWriter& w);  // members of the "link" status object

}  // namespace ble
}  // namespace nerf_link

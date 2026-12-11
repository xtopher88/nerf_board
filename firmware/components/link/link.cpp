// The link task: bytes from Bluetooth go through the frame reader to the command table, one request at a time, and
// replies go back the same way. It runs at low priority on core 0, so a flood of requests cannot starve sound or LEDs
// (firmware-plan.md section 10, "Pacing").
#include <atomic>
#include <cstring>

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "link/link.h"
#include "link_internal.h"
#include "nerf_core/hwtest.h"
#include "nerf_core/json.h"

namespace nerf_link {
namespace {

const char* TAG = "link";

constexpr size_t kRxBuffer = 20 * 1024;  // more than one whole request: the client waits for each reply
constexpr uint32_t kTaskStack = 8192;    // exec runs test commands on this stack, as the consoles do
constexpr UBaseType_t kTaskPriority = 2;

StreamBufferHandle_t g_rx = nullptr;
Server* g_server = nullptr;
std::atomic<bool> g_reset{false};
std::atomic<bool> g_reboot{false};
std::atomic<uint32_t> g_rx_bytes{0};
std::atomic<uint32_t> g_rx_dropped{0};
std::atomic<uint32_t> g_tx_bytes{0};
std::atomic<uint32_t> g_tx_failed{0};
esp_err_t g_init_err = ESP_ERR_INVALID_STATE;

void send(const std::string& bytes) {
    if (ble::send(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()))
        g_tx_bytes += bytes.size();
    else
        ++g_tx_failed;
}

void link_task(void*) {
    static uint8_t buf[512];
    for (;;) {
        const size_t n = xStreamBufferReceive(g_rx, buf, sizeof buf, pdMS_TO_TICKS(250));
        if (g_reset.exchange(false)) {
            g_server->reset();
            files_tick(true);
        }
        if (n) g_server->feed(buf, n);
        files_tick(false);
        if (g_reboot.load()) {
            vTaskDelay(pdMS_TO_TICKS(500));  // let the reply's notifications leave
            files_tick(true);
            ESP_LOGI(TAG, "restarting (asked over the link)");
            esp_restart();
        }
    }
}

void status(hwtest::JsonWriter& w) {
    w.begin_object();
    if (g_init_err != ESP_OK) {
        w.kv("error", esp_err_to_name(g_init_err)).end_object();
        return;
    }
    w.kv("transport", "ble");
    ble::status(w);
    const Server::Stats st = g_server->stats();
    w.kv("requests", static_cast<unsigned long>(st.requests))
        .kv("errors", static_cast<unsigned long>(st.errors))
        .kv("bad_frames", static_cast<unsigned long>(st.bad_frames))
        .kv("last_bad", g_server->last_bad())
        .kv("rx_bytes", static_cast<unsigned long>(g_rx_bytes.load()))
        .kv("rx_dropped", static_cast<unsigned long>(g_rx_dropped.load()))
        .kv("tx_bytes", static_cast<unsigned long>(g_tx_bytes.load()))
        .kv("tx_failed", static_cast<unsigned long>(g_tx_failed.load()))
        .kv("files_open", files_open())
        .end_object();
}

hwtest::Result cmd_status(hwtest::Context& c) {
    if (g_init_err != ESP_OK) {
        c.printf("the link did not start: %s\n", esp_err_to_name(g_init_err));
        return hwtest::Result::Fail;
    }
    const Server::Stats st = g_server->stats();
    c.printf("Bluetooth name %s, %s, MTU %u\n", ble::name(),
             ble::connected() ? (ble::subscribed() ? "connected and subscribed" : "connected, not subscribed")
                              : "advertising",
             ble::mtu());
    c.printf("requests %lu, errors %lu, bad frames %lu (%s), rx %lu bytes (%lu dropped), tx %lu bytes (%lu failed)\n",
             (unsigned long)st.requests, (unsigned long)st.errors, (unsigned long)st.bad_frames, g_server->last_bad(),
             (unsigned long)g_rx_bytes.load(), (unsigned long)g_rx_dropped.load(), (unsigned long)g_tx_bytes.load(),
             (unsigned long)g_tx_failed.load());
    return hwtest::Result::Pass;
}

}  // namespace

void on_rx(const uint8_t* p, size_t n) {
    if (!g_rx) return;
    g_rx_bytes += n;
    const size_t put = xStreamBufferSend(g_rx, p, n, 0);
    if (put < n) g_rx_dropped += n - put;
}

void on_disconnect() {
    g_reset = true;
    if (g_rx) xStreamBufferReset(g_rx);  // may fail if the task is reading; the reset flag covers that
}

void reboot_after_reply() { g_reboot = true; }

esp_err_t init() {
    hwtest::add_status("link", status);
    hwtest::add({"link.status", "", "Bluetooth link: name, connection, MTU and counters", cmd_status, hwtest::kAuto});

    g_rx = xStreamBufferCreate(kRxBuffer, 1);
    if (!g_rx) return g_init_err = ESP_ERR_NO_MEM;
    g_server = new Server(send);
    add_commands(*g_server);
    if (xTaskCreatePinnedToCore(link_task, "link", kTaskStack, nullptr, kTaskPriority, nullptr, 0) != pdPASS)
        return g_init_err = ESP_ERR_NO_MEM;
    g_init_err = ble::start();
    if (g_init_err != ESP_OK) ESP_LOGE(TAG, "Bluetooth did not start: %s", esp_err_to_name(g_init_err));
    return g_init_err;
}

}  // namespace nerf_link

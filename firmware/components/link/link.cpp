// The link task: bytes from Bluetooth go through the frame reader to the command table, one request at a time, and
// replies go back the same way. It runs at low priority on core 0, so a flood of requests cannot starve sound or LEDs
// (firmware-plan.md section 10, "Pacing").
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "imu/imu.h"
#include "inputs/inputs.h"
#include "link/link.h"
#include "link/sense.h"
#include "link_internal.h"
#include "nerf_core/hwtest.h"
#include "nerf_core/json.h"
#include "power/power.h"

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

// Requests and the pump from other modules (link.h). Commands added before the server exists wait here.
std::mutex g_ext_mx;
std::vector<std::pair<std::string, Server::Handler>> g_ext_pending;
std::atomic<Pump> g_pump{nullptr};
bool g_pump_wants = false;  // link task only

void take_ext_commands() {
    std::lock_guard<std::mutex> l(g_ext_mx);
    for (auto& c : g_ext_pending) g_server->add(c.first.c_str(), std::move(c.second));
    g_ext_pending.clear();
}

void send(const std::string& bytes) {
    if (ble::send(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()))
        g_tx_bytes += bytes.size();
    else
        ++g_tx_failed;
}

// ---- the motion stream ----
// imu.stream {hz} sends "imu" events of the sensor's samples until imu.stream {hz: 0} or the client goes:
//   {"ev": "imu", "t": [us, ...], "a": [x, y, z, ...] in mg, "g": [x, y, z, ...] in 0.1 deg/s, "lost": n}
// in the sensor's own axes. One event every 40 ms (8 samples at 200 Hz). "lost" counts samples skipped since the
// stream started, when a long request held the task for more than the IMU's history (320 ms).
constexpr uint32_t kStreamMaxHz = 200;
constexpr int64_t kStreamEveryUs = 40000;
constexpr size_t kStreamBatch = imu::kHistory;

struct Stream {
    uint32_t hz = 0;
    uint32_t cursor = 0;
    int64_t due_us = 0;  // the next sample to keep is the first at or after this
    int64_t last_sent_us = 0;
    uint32_t lost = 0;
    uint32_t samples = 0;
};
Stream g_stream;  // link task only

void stream_tick() {
    Stream& st = g_stream;
    if (!st.hz || !ble::subscribed()) return;
    const int64_t now = esp_timer_get_time();
    if (now - st.last_sent_us < kStreamEveryUs) return;
    st.last_sent_us = now;
    static imu::Sample got[kStreamBatch];
    const size_t n = imu::since(st.cursor, got, kStreamBatch, &st.lost);
    // Below the sensor's 200 Hz, keep the first sample at or after each due time, on a fixed schedule. The sample
    // times jitter by about a millisecond: half the sensor's 5 ms period is allowed early.
    const int64_t period = 1000000 / st.hz;
    size_t k = 0;
    for (size_t i = 0; i < n; ++i) {
        const int64_t t = got[i].t_us;
        if (t < st.due_us - 2500) continue;
        st.due_us = (t - st.due_us > period) ? t + period : st.due_us + period;  // behind (a gap): start again
        got[k++] = got[i];
    }
    if (!k) return;
    st.samples += k;
    g_server->event("imu", [&](Reply& r) {
        Writer& t = r.key("t").array(k);
        for (size_t i = 0; i < k; ++i) t.integer(got[i].t_us);
        Writer& a = r.key("a").array(3 * k);
        for (size_t i = 0; i < k; ++i)
            a.integer(lroundf(got[i].ax * 1000.0f)).integer(lroundf(got[i].ay * 1000.0f)).integer(lroundf(got[i].az * 1000.0f));
        Writer& g = r.key("g").array(3 * k);
        for (size_t i = 0; i < k; ++i)
            g.integer(lroundf(got[i].gx * 10.0f)).integer(lroundf(got[i].gy * 10.0f)).integer(lroundf(got[i].gz * 10.0f));
        r.key("lost").integer(st.lost);
    });
}

// imu.stream {hz}: 1 to 200 starts or changes the stream, 0 stops it. Replies with the rate used.
void cmd_imu_stream(const engine::Value& req, Reply& r) {
    const double want = req["hz"].as_number(kStreamMaxHz);
    if (!(want >= 0 && want <= kStreamMaxHz)) return r.fail("hz must be 0 to 200");
    const uint32_t hz = static_cast<uint32_t>(lround(want));
    if (hz && !imu::ready()) return r.fail("the motion sensor is not running");
    if (hz && !g_stream.hz) {
        g_stream = Stream{};
        g_stream.cursor = imu::stored();
    }
    g_stream.hz = hz;
    r.key("hz").integer(hz);
    r.key("every_ms").integer(kStreamEveryUs / 1000);
}

// ---- the sensors stream ----
// sense.stream {on} sends a "sense" event (link/sense.h) whenever a button, USB power or the charger changes, or the
// battery moves by 10 mV (at most once a second), until sense.stream {on: false} or the client goes. The reply holds
// the same members, so the page has the state at once. The link task looks every 10 ms while it streams; a press is
// at least two debounce times (20 ms) long, so none is missed.
bool g_sense_on = false;  // link task only
SenseTracker g_sense;

SenseState sense_now() {
    SenseState s;
    s.trigger = inputs::pressed(inputs::Button::Trigger);
    s.side = inputs::pressed(inputs::Button::Mode);
    s.usb = power::usb_present();
    s.mv = power::battery_mv();
    s.charge = power::to_string(power::charge_state());
    return s;
}

int64_t now_ms() { return esp_timer_get_time() / 1000; }

void sense_tick() {
    if (!g_sense_on || !ble::subscribed()) return;
    const SenseState s = sense_now();
    const int64_t t = now_ms();
    if (!g_sense.update(s, t)) return;
    g_server->event("sense", [&](Reply& r) { write_sense(r, s, t); });
}

// sense.stream {on}: true starts the stream, false stops it. Replies with the state now.
void cmd_sense_stream(const engine::Value& req, Reply& r) {
    const engine::Value* on = req.find("on");
    g_sense_on = on ? (on->is_bool() ? on->as_bool() : on->as_number(0) != 0) : true;
    const SenseState s = sense_now();
    const int64_t t = now_ms();
    g_sense.reset();
    g_sense.update(s, t);  // the reply carries this state: the next event comes on a change
    r.key("on").boolean(g_sense_on);
    write_sense(r, s, t);
}

void link_task(void*) {
    static uint8_t buf[512];
    for (;;) {
        // While streaming, wake often enough to send an event every kStreamEveryUs.
        const TickType_t wait = pdMS_TO_TICKS(g_stream.hz || g_sense_on || g_pump_wants ? 10 : 250);
        const size_t n = xStreamBufferReceive(g_rx, buf, sizeof buf, wait ? wait : 1);
        const bool was_reset = g_reset.exchange(false);
        if (was_reset) {
            g_server->reset();
            g_stream.hz = 0;
            g_sense_on = false;
            files_tick(true);
        }
        take_ext_commands();
        if (n) g_server->feed(buf, n);
        stream_tick();
        sense_tick();
        if (Pump pump = g_pump.load()) {
            const int64_t t = now_ms();
            if (was_reset) pump(false, t);
            g_pump_wants = ble::subscribed() && pump(true, t);
        }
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

void add_command(const char* op, Server::Handler handler) {
    std::lock_guard<std::mutex> l(g_ext_mx);
    g_ext_pending.emplace_back(op, std::move(handler));
}

void set_pump(Pump fn) { g_pump.store(fn); }

void send_event(const char* ev, const std::function<void(Reply&)>& fill) {
    if (g_server) g_server->event(ev, fill);
}

bool files_busy() { return files_active(); }

esp_err_t init() {
    hwtest::add_status("link", status);
    hwtest::add({"link.status", "", "Bluetooth link: name, connection, MTU and counters", cmd_status, hwtest::kAuto});

    g_rx = xStreamBufferCreate(kRxBuffer, 1);
    if (!g_rx) return g_init_err = ESP_ERR_NO_MEM;
    g_server = new Server(send);
    add_commands(*g_server);
    take_ext_commands();
    g_server->add("imu.stream", cmd_imu_stream);
    g_server->add("sense.stream", cmd_sense_stream);
    if (xTaskCreatePinnedToCore(link_task, "link", kTaskStack, nullptr, kTaskPriority, nullptr, 0) != pdPASS)
        return g_init_err = ESP_ERR_NO_MEM;
    g_init_err = ble::start();
    if (g_init_err != ESP_OK) ESP_LOGE(TAG, "Bluetooth did not start: %s", esp_err_to_name(g_init_err));
    return g_init_err;
}

}  // namespace nerf_link

// Bluetooth LE transport for the link: NimBLE, one connection, one custom GATT service, the Battery Service.
//
//   service  b1a57e40-0001-4f58-9a2b-6e6572660001
//     rx     b1a57e40-0002-...  write, write without response: the client's request frames, in pieces of any size
//     tx     b1a57e40-0003-...  notify: replies and events, in pieces of up to MTU - 3 bytes
//   0x180F Battery Service, 0x2A19 level (read)
//
// The byte stream is cut anywhere; frames are joined again at 0x00 (codec.h). Advertising: the name NERF-XXXX (from the
// Bluetooth MAC) in the advertisement, the service UUID in the scan response. No pairing yet (firmware-plan.md D8:
// a pairing window opened on the blaster comes later), so anyone in range can connect while the board advertises.
#include <algorithm>
#include <atomic>
#include <cstring>

#include "esp_log.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "link_internal.h"
#include "nerf_core/json.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "power/power.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

namespace nerf_link::ble {
namespace {

const char* TAG = "link_ble";

constexpr uint16_t kPreferredMtu = 517;
constexpr uint32_t kSendTimeoutMs = 3000;  // give up on a reply if the stack has no buffers for this long

// UUIDs, least significant byte first.
const ble_uuid128_t kSvcUuid = BLE_UUID128_INIT(0x01, 0x00, 0x66, 0x72, 0x65, 0x6e, 0x2b, 0x9a, 0x58, 0x4f, 0x01, 0x00,
                                                0x40, 0x7e, 0xa5, 0xb1);
const ble_uuid128_t kRxUuid = BLE_UUID128_INIT(0x01, 0x00, 0x66, 0x72, 0x65, 0x6e, 0x2b, 0x9a, 0x58, 0x4f, 0x02, 0x00,
                                               0x40, 0x7e, 0xa5, 0xb1);
const ble_uuid128_t kTxUuid = BLE_UUID128_INIT(0x01, 0x00, 0x66, 0x72, 0x65, 0x6e, 0x2b, 0x9a, 0x58, 0x4f, 0x03, 0x00,
                                               0x40, 0x7e, 0xa5, 0xb1);
const ble_uuid16_t kBatterySvcUuid = BLE_UUID16_INIT(0x180F);
const ble_uuid16_t kBatteryLevelUuid = BLE_UUID16_INIT(0x2A19);

char g_name[16] = "NERF";
uint8_t g_own_addr_type = 0;
uint16_t g_tx_handle = 0;
uint16_t g_battery_handle = 0;
std::atomic<uint16_t> g_conn{BLE_HS_CONN_HANDLE_NONE};
std::atomic<uint16_t> g_mtu{23};
std::atomic<bool> g_subscribed{false};
std::atomic<bool> g_advertising{false};
std::atomic<uint32_t> g_connects{0};
std::atomic<uint32_t> g_notify_retries{0};
std::atomic<int> g_last_disconnect{0};
std::atomic<uint16_t> g_interval_x125{0};
std::atomic<int> g_mtu_exchange_rc{0};
std::atomic<int> g_dle_rc{0};  // ble_gap_set_data_len's result
std::atomic<int> g_phy_rc{0};  // ble_gap_set_prefered_le_phy's result  // our MTU exchange: 1 under way, 0 done, else the error  // connection interval, units of 1.25 ms

ble_gatt_chr_def g_link_chrs[3];
ble_gatt_chr_def g_battery_chrs[2];
ble_gatt_svc_def g_svcs[3];

// Battery percent from the cell voltage: a rough straight line from 3.3 V (0 %) to 4.15 V (100 %).
uint8_t battery_percent() {
    const int mv = power::battery_mv();
    if (mv <= 3300) return 0;
    if (mv >= 4150) return 100;
    return static_cast<uint8_t>((mv - 3300) * 100 / (4150 - 3300));
}

int access_cb(uint16_t conn, uint16_t attr, ble_gatt_access_ctxt* ctxt, void*) {
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        uint8_t buf[512];
        uint16_t len = 0;
        if (ble_hs_mbuf_to_flat(ctxt->om, buf, sizeof buf, &len) != 0) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        on_rx(buf, len);
        return 0;
    }
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR && attr == g_battery_handle) {
        const uint8_t level = battery_percent();
        return os_mbuf_append(ctxt->om, &level, 1) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

int gap_event(ble_gap_event* ev, void*);

int on_mtu(uint16_t, const ble_gatt_error* error, uint16_t mtu, void*) {
    if (error && error->status == 0) g_mtu = mtu;
    g_mtu_exchange_rc = error ? error->status : -1;
    return 0;
}

// Ask for what makes the link fast: a large MTU (Windows does not always ask by itself), long link-layer packets, and a
// short connection interval. The central may refuse or adjust any of them; the link works either way.
void tune_connection(uint16_t conn) {
    int rc = ble_gattc_exchange_mtu(conn, on_mtu, nullptr);
    g_mtu_exchange_rc = rc == 0 ? 1 : rc;  // 1: under way
    if (rc != 0) ESP_LOGW(TAG, "MTU exchange not started: %d", rc);
    rc = ble_gap_set_data_len(conn, 251, 2120);
    g_dle_rc = rc;
    if (rc != 0) ESP_LOGW(TAG, "data length not set: %d", rc);
    rc = ble_gap_set_prefered_le_phy(conn, BLE_GAP_LE_PHY_2M_MASK, BLE_GAP_LE_PHY_2M_MASK, 0);
    g_phy_rc = rc;
    if (rc != 0) ESP_LOGW(TAG, "2M PHY not requested: %d", rc);
    ble_gap_upd_params p = {};
    p.itvl_min = 6;   // 7.5 ms (units of 1.25 ms)
    p.itvl_max = 12;  // 15 ms
    p.latency = 0;
    p.supervision_timeout = 400;  // 4 s (units of 10 ms)
    rc = ble_gap_update_params(conn, &p);
    if (rc != 0) ESP_LOGW(TAG, "connection parameters not requested: %d", rc);
}

void advertise() {
    ble_hs_adv_fields f = {};
    f.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    f.name = reinterpret_cast<uint8_t*>(g_name);
    f.name_len = static_cast<uint8_t>(strlen(g_name));
    f.name_is_complete = 1;
    f.tx_pwr_lvl_is_present = 1;
    f.tx_pwr_lvl = BLE_HS_ADV_TX_PWR_LVL_AUTO;
    int rc = ble_gap_adv_set_fields(&f);
    if (rc != 0) {
        ESP_LOGE(TAG, "advertising fields: %d", rc);
        return;
    }
    ble_hs_adv_fields rsp = {};
    rsp.uuids128 = &kSvcUuid;
    rsp.num_uuids128 = 1;
    rsp.uuids128_is_complete = 1;
    rc = ble_gap_adv_rsp_set_fields(&rsp);
    if (rc != 0) {
        ESP_LOGE(TAG, "scan response fields: %d", rc);
        return;
    }
    ble_gap_adv_params p = {};
    p.conn_mode = BLE_GAP_CONN_MODE_UND;
    p.disc_mode = BLE_GAP_DISC_MODE_GEN;
    rc = ble_gap_adv_start(g_own_addr_type, nullptr, BLE_HS_FOREVER, &p, gap_event, nullptr);
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGE(TAG, "advertising did not start: %d", rc);
        return;
    }
    g_advertising = true;
}

int gap_event(ble_gap_event* ev, void*) {
    switch (ev->type) {
        case BLE_GAP_EVENT_CONNECT:
            g_advertising = false;
            if (ev->connect.status == 0) {
                g_conn = ev->connect.conn_handle;
                g_mtu = 23;
                {
                    ble_gap_conn_desc d;
                    if (ble_gap_conn_find(ev->connect.conn_handle, &d) == 0) g_interval_x125 = d.conn_itvl;
                }
                g_subscribed = false;
                ++g_connects;
                ESP_LOGI(TAG, "connected (handle %d)", ev->connect.conn_handle);
                tune_connection(ev->connect.conn_handle);
            } else {
                advertise();
            }
            return 0;
        case BLE_GAP_EVENT_DISCONNECT:
            ESP_LOGI(TAG, "disconnected (reason 0x%x)", ev->disconnect.reason);
            g_last_disconnect = ev->disconnect.reason;
            g_conn = BLE_HS_CONN_HANDLE_NONE;
            g_subscribed = false;
            g_mtu = 23;
            on_disconnect();
            advertise();
            return 0;
        case BLE_GAP_EVENT_ADV_COMPLETE:
            g_advertising = false;
            if (g_conn == BLE_HS_CONN_HANDLE_NONE) advertise();
            return 0;
        case BLE_GAP_EVENT_SUBSCRIBE:
            if (ev->subscribe.attr_handle == g_tx_handle) {
                g_subscribed = ev->subscribe.cur_notify != 0;
                ESP_LOGI(TAG, "client %s replies", g_subscribed ? "subscribed to" : "unsubscribed from");
            }
            return 0;
        case BLE_GAP_EVENT_CONN_UPDATE: {
            ble_gap_conn_desc d;
            if (ble_gap_conn_find(ev->conn_update.conn_handle, &d) == 0) {
                g_interval_x125 = d.conn_itvl;
                ESP_LOGI(TAG, "connection interval %d.%02d ms", d.conn_itvl * 125 / 100, d.conn_itvl * 125 % 100);
            }
            return 0;
        }
        case BLE_GAP_EVENT_MTU:
            g_mtu = ev->mtu.value;
            ESP_LOGI(TAG, "MTU %d", ev->mtu.value);
            return 0;
        default:
            return 0;
    }
}

void on_sync() {
    int rc = ble_hs_util_ensure_addr(0);
    if (rc == 0) rc = ble_hs_id_infer_auto(0, &g_own_addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "no Bluetooth address: %d", rc);
        return;
    }
    advertise();
    ESP_LOGI(TAG, "advertising as %s", g_name);
}

void on_reset(int reason) {
    g_advertising = false;
    ESP_LOGW(TAG, "Bluetooth host reset: %d", reason);
}

void host_task(void*) {
    nimble_port_run();  // returns only after nimble_port_stop()
    nimble_port_freertos_deinit();
}

}  // namespace

esp_err_t start() {
    uint8_t mac[6] = {};
    esp_read_mac(mac, ESP_MAC_BT);
    snprintf(g_name, sizeof g_name, "NERF-%02X%02X", mac[4], mac[5]);

    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) return err;

    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;

    g_link_chrs[0] = {};
    g_link_chrs[0].uuid = &kRxUuid.u;
    g_link_chrs[0].access_cb = access_cb;
    g_link_chrs[0].flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP;
    g_link_chrs[1] = {};
    g_link_chrs[1].uuid = &kTxUuid.u;
    g_link_chrs[1].access_cb = access_cb;
    g_link_chrs[1].flags = BLE_GATT_CHR_F_NOTIFY;
    g_link_chrs[1].val_handle = &g_tx_handle;
    g_link_chrs[2] = {};

    g_battery_chrs[0] = {};
    g_battery_chrs[0].uuid = &kBatteryLevelUuid.u;
    g_battery_chrs[0].access_cb = access_cb;
    g_battery_chrs[0].flags = BLE_GATT_CHR_F_READ;
    g_battery_chrs[0].val_handle = &g_battery_handle;
    g_battery_chrs[1] = {};

    g_svcs[0] = {};
    g_svcs[0].type = BLE_GATT_SVC_TYPE_PRIMARY;
    g_svcs[0].uuid = &kSvcUuid.u;
    g_svcs[0].characteristics = g_link_chrs;
    g_svcs[1] = {};
    g_svcs[1].type = BLE_GATT_SVC_TYPE_PRIMARY;
    g_svcs[1].uuid = &kBatterySvcUuid.u;
    g_svcs[1].characteristics = g_battery_chrs;
    g_svcs[2] = {};

    ble_svc_gap_init();
    ble_svc_gatt_init();
    int rc = ble_gatts_count_cfg(g_svcs);
    if (rc == 0) rc = ble_gatts_add_svcs(g_svcs);
    if (rc == 0) rc = ble_svc_gap_device_name_set(g_name);
    if (rc != 0) {
        ESP_LOGE(TAG, "GATT setup failed: %d", rc);
        nimble_port_deinit();
        return ESP_FAIL;
    }
    ble_att_set_preferred_mtu(kPreferredMtu);
    nimble_port_freertos_init(host_task);
    return ESP_OK;
}

constexpr size_t kMaxNotify = 512;  // BLE_ATT_ATTR_MAX_LEN

bool send(const uint8_t* p, size_t n) {
    size_t at = 0;
    while (at < n) {
        const uint16_t conn = g_conn;
        if (conn == BLE_HS_CONN_HANDLE_NONE || !g_subscribed) return false;
        // At most MTU - 3, and at most 512: the longest attribute value Bluetooth allows. Android cuts a longer
        // notification to 512 bytes (with MTU 517 the pieces would be 514), which breaks every multi-piece frame.
        const size_t piece = std::min({n - at, static_cast<size_t>(mtu() - 3), kMaxNotify});
        const TickType_t t0 = xTaskGetTickCount();
        for (;;) {
            os_mbuf* om = ble_hs_mbuf_from_flat(p + at, static_cast<uint16_t>(piece));
            int rc = om ? ble_gatts_notify_custom(conn, g_tx_handle, om) : BLE_HS_ENOMEM;  // consumes om
            if (rc == 0) break;
            if (rc != BLE_HS_ENOMEM && rc != BLE_HS_EBUSY) {
                ESP_LOGW(TAG, "notify failed: %d", rc);
                return false;
            }
            ++g_notify_retries;
            if (xTaskGetTickCount() - t0 > pdMS_TO_TICKS(kSendTimeoutMs) || g_conn != conn) return false;
            vTaskDelay(pdMS_TO_TICKS(5));  // the stack's buffers free as packets leave
        }
        at += piece;
    }
    return true;
}

bool connected() { return g_conn != BLE_HS_CONN_HANDLE_NONE; }
bool subscribed() { return g_subscribed; }
uint16_t mtu() {
    // Ask the stack: the exchange can finish before or after our own request, and only the stack knows the result.
    const uint16_t conn = g_conn;
    if (conn == BLE_HS_CONN_HANDLE_NONE) return 23;
    const uint16_t m = ble_att_mtu(conn);
    if (m >= 23) g_mtu = m;
    return m >= 23 ? m : 23;
}
const char* name() { return g_name; }

void status(hwtest::JsonWriter& w) {
    w.kv("name", g_name)
        .kv("advertising", g_advertising.load())
        .kv("connected", connected())
        .kv("subscribed", g_subscribed.load())
        .kv("mtu", static_cast<unsigned>(mtu()))
        .kv("interval_ms", g_interval_x125.load() * 1.25, 2)
        .kv("mtu_exchange", g_mtu_exchange_rc.load())
        .kv("dle_rc", g_dle_rc.load())
        .kv("phy_rc", g_phy_rc.load());
    uint8_t tx_phy = 0, rx_phy = 0;
    const uint16_t conn = g_conn;
    if (conn != BLE_HS_CONN_HANDLE_NONE && ble_gap_read_le_phy(conn, &tx_phy, &rx_phy) == 0)
        w.kv("phy", tx_phy == BLE_GAP_LE_PHY_2M ? "2M" : tx_phy == BLE_GAP_LE_PHY_1M ? "1M" : "coded");
    w.kv("connects", static_cast<unsigned long>(g_connects.load()))
        .kv("last_disconnect", g_last_disconnect.load())
        .kv("notify_retries", static_cast<unsigned long>(g_notify_retries.load()));
}

}  // namespace nerf_link::ble

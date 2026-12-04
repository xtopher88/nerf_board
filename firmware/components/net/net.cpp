// Wi-Fi setup (BLE provisioning and the kiln-style captive portal) and the hardware test web page.
//
// One task (net_task) owns every change of mode, so the radio is never reconfigured from two places at once:
//
//   start ── saved network? ── yes ──► join (~15 s) ── ok ──► station: test page, nerf.local
//                │                        │
//                no                     failed
//                ▼                        ▼
//          setup mode: BLE provisioning (NERF-XXXX) + open AP NERF-Setup-XXXX with the captive portal
//                │
//   credentials from the app or the portal ──► saved in NVS ──► reboot ──► start
//
// As on the kiln bridge, setup always ends in a reboot, so there is one path into "station" and it is the one
// every cold start takes. Credentials live in our own NVS namespace (wifi_manager.c).

#include "net/net.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "captive_dns.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "mdns.h"
#include "nerf_core/hwtest.h"
#include "nerf_core/json.h"
#include "network_provisioning/manager.h"
#include "network_provisioning/scheme_ble.h"
#include "nvs.h"
#include "portal.h"
#include "sdkconfig.h"
#include "web.h"
#include "wifi_manager.h"

namespace net {
namespace {

const char* TAG = "net";

#ifdef CONFIG_NERF_NET_SETUP_PORTAL
constexpr bool kPortal = true;
#else
constexpr bool kPortal = false;
#endif

constexpr const char* kNvsNs = "net";
constexpr const char* kKeyPop = "pop";
constexpr const char* kKeySetupOnce = "setup_once";
constexpr const char* kMdnsHost = "nerf";
constexpr uint32_t kApplyDelayMs = 300;  // lets a command's HTTP reply leave before the radio changes
constexpr uint32_t kRebootDelayMs = 1000;
constexpr uint32_t kProvConnAttempts = 5;

enum class Mode : uint8_t { Failed, Off, Joining, Station, Setup };

const char* to_string(Mode m) {
    switch (m) {
        case Mode::Failed: return "failed";
        case Mode::Off: return "off";
        case Mode::Joining: return "joining";
        case Mode::Station: return "station";
        case Mode::Setup: return "setup";
    }
    return "?";
}

enum class Msg : uint8_t { Start, Setup, Off, On, SetupTimeout };

// Shared with the status provider, the commands and the event handlers, which run on other tasks. Guarded by
// g_lock; copy it out with state().
struct State {
    Mode mode = Mode::Failed;
    bool ble = false;     // BLE provisioning advertising
    bool portal = false;  // setup AP and captive portal up
    bool cred_received = false;
    bool prov_saved = false;
    char joining[WIFI_SSID_MAX_LEN + 1] = {};
    wifi_creds_t prov_creds = {};  // received over BLE, saved once they work
};

portMUX_TYPE g_lock = portMUX_INITIALIZER_UNLOCKED;
State g_state;
esp_err_t g_init_err = ESP_ERR_INVALID_STATE;  // written once in init(), before the task and handlers exist

// Written in init() before anything else runs, then read only.
QueueHandle_t g_queue = nullptr;
esp_timer_handle_t g_setup_timer = nullptr;
char g_id[5] = "0000";  // from the MAC: NERF-<id>, NERF-Setup-<id>, nerf-<id>
char g_ble_name[16] = {};
char g_pop[12] = {};

bool g_mdns = false;  // net_task only (read by status: a stale bool is harmless)

State state() {
    taskENTER_CRITICAL(&g_lock);
    State s = g_state;
    taskEXIT_CRITICAL(&g_lock);
    return s;
}

template <typename F>
void update(F&& f) {
    taskENTER_CRITICAL(&g_lock);
    f(g_state);
    taskEXIT_CRITICAL(&g_lock);
}

void set_mode(Mode m) {
    update([m](State& s) { s.mode = m; });
}

bool post(Msg m) { return g_queue && xQueueSend(g_queue, &m, 0) == pdTRUE; }

// ---- NVS: the proof of possession and the one-shot "start in setup mode" flag ----

// A random PoP made once and kept, so it can go on a label later. It is not derived from the MAC, which BLE
// advertises.
void load_pop() {
    nvs_handle_t h;
    if (nvs_open(kNvsNs, NVS_READWRITE, &h) == ESP_OK) {
        size_t len = sizeof g_pop;
        if (nvs_get_str(h, kKeyPop, g_pop, &len) == ESP_OK && strlen(g_pop) >= 8) {
            nvs_close(h);
            return;
        }
        static const char kAlphabet[] = "abcdefghjkmnpqrstuvwxyz23456789";  // no 0/o, 1/l/i
        for (int i = 0; i < 8; ++i) g_pop[i] = kAlphabet[esp_random() % (sizeof kAlphabet - 1)];
        g_pop[8] = '\0';
        nvs_set_str(h, kKeyPop, g_pop);
        nvs_commit(h);
        nvs_close(h);
        return;
    }
    snprintf(g_pop, sizeof g_pop, "nerf%s", g_id);  // NVS failed: still usable, but guessable
    ESP_LOGW(TAG, "NVS unavailable: using a weak proof of possession");
}

void set_setup_once() {
    nvs_handle_t h;
    if (nvs_open(kNvsNs, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, kKeySetupOnce, 1);
    nvs_commit(h);
    nvs_close(h);
}

bool take_setup_once() {
    nvs_handle_t h;
    if (nvs_open(kNvsNs, NVS_READWRITE, &h) != ESP_OK) return false;
    uint8_t v = 0;
    bool set = nvs_get_u8(h, kKeySetupOnce, &v) == ESP_OK && v;
    if (set) {
        nvs_erase_key(h, kKeySetupOnce);
        nvs_commit(h);
    }
    nvs_close(h);
    return set;
}

// ---- setup mode ----

void url_encode(const char* in, char* out, size_t n) {
    static const char kHex[] = "0123456789ABCDEF";
    size_t o = 0;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(in); *p && o + 4 < n; ++p) {
        if (isalnum(*p) || strchr("-_.~", *p)) {
            out[o++] = static_cast<char>(*p);
        } else {
            out[o++] = '%';
            out[o++] = kHex[*p >> 4];
            out[o++] = kHex[*p & 15];
        }
    }
    out[o] = '\0';
}

void print_setup_help() {
    char qr[128], qr_url[256];
    snprintf(qr, sizeof qr, "{\"ver\":\"v1\",\"name\":\"%s\",\"pop\":\"%s\",\"transport\":\"ble\"}", g_ble_name,
             g_pop);
    url_encode(qr, qr_url, sizeof qr_url);
    State s = state();
    printf("\n==== Wi-Fi setup ====\n");
    if (s.ble) {
        printf("Bluetooth: in the \"ESP BLE Provisioning\" app pick %s, proof of possession: %s\n", g_ble_name, g_pop);
        printf("  QR payload: %s\n", qr);
        printf("  QR picture: https://espressif.github.io/esp-jumpstart/qrcode.html?data=%s\n", qr_url);
    }
    if (s.portal)
        printf("Wi-Fi: join the open network \"%s-%s\"; the sign-in page opens (or browse to http://%s/)\n",
               PORTAL_AP_SSID_PREFIX, g_id, PORTAL_AP_IP);
    printf("=====================\n\n");
    fflush(stdout);
}

void arm_setup_timer() {
#if CONFIG_NERF_NET_SETUP_TIMEOUT_MIN > 0
    esp_timer_stop(g_setup_timer);
    esp_timer_start_once(g_setup_timer, static_cast<uint64_t>(CONFIG_NERF_NET_SETUP_TIMEOUT_MIN) * 60 * 1000000);
#endif
}

esp_err_t start_ble_provisioning() {
    network_prov_mgr_config_t cfg = {};
    cfg.scheme = network_prov_scheme_ble;
    // The stock BLE scheme switches Wi-Fi to STA when credentials arrive, which would drop the setup AP while a
    // phone may still be on it. APSTA keeps it up; the reboot after saving ends it anyway.
    cfg.scheme.wifi_mode = kPortal ? WIFI_MODE_APSTA : WIFI_MODE_STA;
    cfg.scheme_event_handler = NETWORK_PROV_EVENT_HANDLER_NONE;  // keep BT memory: net.setup may start it again
    cfg.app_event_handler = NETWORK_PROV_EVENT_HANDLER_NONE;
    cfg.network_prov_wifi_conn_cfg.wifi_conn_attempts = kProvConnAttempts;
    cfg.mode = NETWORK_PROV_MODE_FULL;

    esp_err_t err = network_prov_mgr_init(cfg);
    if (err != ESP_OK) return err;
    // Starts Wi-Fi in STA mode (for the app's scan) and BLE advertising.
    err = network_prov_mgr_start_provisioning(NETWORK_PROV_SECURITY_1, g_pop, g_ble_name, nullptr);
    if (err != ESP_OK) network_prov_mgr_deinit();
    return err;
}

void stop_setup() {
    State s = state();
    if (g_setup_timer) esp_timer_stop(g_setup_timer);
    if (s.ble) network_prov_mgr_deinit();  // stops the service and BLE, and waits for it
    if (s.portal) {
        portal_server_stop();
        captive_dns_stop();
    }
    update([](State& st) { st.ble = st.portal = st.cred_received = false; });
}

esp_err_t start_portal() {
    if (!kPortal) return ESP_ERR_NOT_SUPPORTED;
    // After start_ble_provisioning(): that forces STA mode; this turns the AP on beside it.
    esp_err_t err = wifi_manager_start_portal_ap();
    if (err == ESP_OK) err = captive_dns_start();
    if (err == ESP_OK) err = portal_server_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "setup portal did not start: %s", esp_err_to_name(err));
        portal_server_stop();
        captive_dns_stop();
    }
    return err;
}

void enter_setup() {
    update([](State& s) {
        s.cred_received = s.prov_saved = false;
        s.joining[0] = '\0';
    });

    esp_err_t ble = start_ble_provisioning();
    if (ble != ESP_OK) ESP_LOGE(TAG, "BLE provisioning did not start: %s", esp_err_to_name(ble));
    bool portal = start_portal() == ESP_OK;
    update([ble, portal](State& s) {
        s.ble = ble == ESP_OK;
        s.portal = portal;
    });

    if (ble != ESP_OK && !portal) {
        ESP_LOGE(TAG, "no way to set up Wi-Fi: radio off");
        wifi_manager_stop();
        set_mode(Mode::Off);
        return;
    }
    set_mode(Mode::Setup);
    arm_setup_timer();
    print_setup_help();
}

// ---- station mode ----

void start_mdns() {
    if (g_mdns) return;
    esp_err_t err = mdns_init();
    if (err == ESP_OK) err = mdns_hostname_set(kMdnsHost);
    if (err == ESP_OK) {
        char inst[32];
        snprintf(inst, sizeof inst, "Nerf board %s", g_id);
        mdns_instance_name_set(inst);
        err = mdns_service_add(nullptr, "_http", "_tcp", 80, nullptr, 0);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "mDNS: %s (use the IP address)", esp_err_to_name(err));
        return;
    }
    g_mdns = true;
}

void on_station() {
    set_mode(Mode::Station);
    esp_err_t err = web::start();
    if (err != ESP_OK) ESP_LOGE(TAG, "test page did not start: %s", esp_err_to_name(err));
    start_mdns();
    char ssid[WIFI_SSID_MAX_LEN + 1], ip[16];
    int8_t rssi = 0;
    wifi_manager_sta_status(ssid, sizeof ssid, ip, sizeof ip, &rssi);
    printf("\nnet: joined \"%s\" (%d dBm). Test page: http://%s/  or  http://%s.local/\n\n", ssid, rssi, ip,
           kMdnsHost);
    fflush(stdout);
}

// Start, or net.on: join the saved network, or open setup mode.
void go_online() {
    Mode m = state().mode;
    if (m == Mode::Station || m == Mode::Joining || m == Mode::Setup) return;

    wifi_creds_t creds;
    bool have = wifi_creds_load(&creds) == ESP_OK;
    if (take_setup_once() || !have) {
        if (!have) ESP_LOGI(TAG, "no saved network");
        enter_setup();
        return;
    }
    update([&creds](State& s) {
        s.mode = Mode::Joining;
        strlcpy(s.joining, creds.ssid, sizeof s.joining);
    });
    if (wifi_manager_connect_sta(&creds) == ESP_OK) {
        on_station();
    } else {
        ESP_LOGW(TAG, "could not join \"%s\": opening setup mode", creds.ssid);
        enter_setup();
    }
}

void go_off() {
    stop_setup();
    wifi_manager_stop();
    set_mode(Mode::Off);
    ESP_LOGI(TAG, "radio off");
}

void on_setup_timeout() {
    State s = state();
    if (s.mode != Mode::Setup) return;
    if (s.cred_received || s.prov_saved || wifi_manager_ap_clients() > 0) {
        arm_setup_timer();  // someone is using it
        return;
    }
    ESP_LOGI(TAG, "setup mode unused for %d min", CONFIG_NERF_NET_SETUP_TIMEOUT_MIN);
    go_off();
    wifi_creds_t creds;
    if (wifi_creds_load(&creds) == ESP_OK) go_online();  // try the saved network again
}

void net_task(void*) {
    for (;;) {
        Msg m;
        if (xQueueReceive(g_queue, &m, portMAX_DELAY) != pdTRUE) continue;
        switch (m) {
            case Msg::Start:
                go_online();
                break;
            case Msg::On:
                vTaskDelay(pdMS_TO_TICKS(kApplyDelayMs));
                go_online();
                break;
            case Msg::Off:
                vTaskDelay(pdMS_TO_TICKS(kApplyDelayMs));
                go_off();
                break;
            case Msg::Setup:
                vTaskDelay(pdMS_TO_TICKS(kApplyDelayMs));
                if (web::started()) {
                    // The test page owns port 80 for the rest of the session and the portal needs it. Restart into
                    // setup mode once; the start after that goes back to the saved network.
                    set_setup_once();
                    wifi_manager_reboot_later(kRebootDelayMs);
                } else if (state().mode != Mode::Setup) {
                    go_off();
                    enter_setup();
                } else {
                    arm_setup_timer();
                    print_setup_help();
                }
                break;
            case Msg::SetupTimeout:
                on_setup_timeout();
                break;
        }
    }
}

// Provisioning events, on the default event loop (the manager's lock is not held here).
void on_prov_event(void*, esp_event_base_t, int32_t id, void* data) {
    switch (id) {
        case NETWORK_PROV_START:
            ESP_LOGI(TAG, "BLE provisioning advertising as %s", g_ble_name);
            break;
        case NETWORK_PROV_WIFI_CRED_RECV: {
            const auto* sta = static_cast<const wifi_sta_config_t*>(data);
            wifi_creds_t c = {};
            strlcpy(c.ssid, reinterpret_cast<const char*>(sta->ssid), sizeof c.ssid);
            strlcpy(c.pass, reinterpret_cast<const char*>(sta->password), sizeof c.pass);
            update([&c](State& s) {
                s.cred_received = true;
                s.prov_creds = c;
            });
            ESP_LOGI(TAG, "BLE: received credentials for \"%s\", trying them", c.ssid);
            break;
        }
        case NETWORK_PROV_WIFI_CRED_FAIL: {
            const auto* reason = static_cast<const network_prov_wifi_sta_fail_reason_t*>(data);
            ESP_LOGW(TAG, "BLE: could not join (%s); the app can try again",
                     *reason == NETWORK_PROV_WIFI_STA_AUTH_ERROR ? "wrong password" : "network not found");
            update([](State& s) { s.cred_received = false; });
            network_prov_mgr_reset_wifi_sm_state_on_failure();
            break;
        }
        case NETWORK_PROV_WIFI_CRED_SUCCESS: {
            wifi_creds_t c;
            update([&c](State& s) {
                c = s.prov_creds;
                s.prov_saved = true;
            });
            esp_err_t err = wifi_creds_save(&c);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "could not save credentials: %s", esp_err_to_name(err));
                break;
            }
            // The manager stops itself CONFIG_NETWORK_PROV_AUTOSTOP_TIMEOUT s after success, which gives the app
            // time to read the result. Restart just after, through the normal start path.
            ESP_LOGI(TAG, "BLE: \"%s\" works and is saved; restarting in %d s", c.ssid,
                     CONFIG_NETWORK_PROV_AUTOSTOP_TIMEOUT + 2);
            wifi_manager_reboot_later((CONFIG_NETWORK_PROV_AUTOSTOP_TIMEOUT + 2) * 1000);
            break;
        }
        default:
            break;
    }
}

void setup_timer_cb(void*) { post(Msg::SetupTimeout); }

// ---- status and commands ----

void status(hwtest::JsonWriter& w) {
    State s = state();
    w.begin_object().kv("mode", to_string(s.mode));
    if (s.mode == Mode::Failed) {
        w.kv("error", esp_err_to_name(g_init_err)).end_object();
        return;
    }
    char ssid[WIFI_SSID_MAX_LEN + 1] = "", ip[16] = "";
    int8_t rssi = 0;
    if (s.mode == Mode::Station) wifi_manager_sta_status(ssid, sizeof ssid, ip, sizeof ip, &rssi);
    w.kv("ssid", s.mode == Mode::Joining ? s.joining : ssid).kv("ip", ip);
    if (s.mode == Mode::Station) w.kv("rssi", static_cast<int>(rssi)).kv("mdns", g_mdns ? "nerf.local" : "");
    w.kv("ble", s.ble ? g_ble_name : "");
    char ap[24] = "";
    if (s.portal) snprintf(ap, sizeof ap, "%s-%s", PORTAL_AP_SSID_PREFIX, g_id);
    w.kv("setup_ap", ap);
    if (s.portal) w.kv("ap_clients", wifi_manager_ap_clients());
    w.end_object();
}

hwtest::Result cmd_status(hwtest::Context& c) {
    State s = state();
    c.printf("mode: %s\n", to_string(s.mode));
    if (s.mode == Mode::Failed) {
        c.printf("the net module did not start: %s\n", esp_err_to_name(g_init_err));
        return hwtest::Result::Fail;
    }
    wifi_creds_t saved;
    bool have = wifi_creds_load(&saved) == ESP_OK;
    c.printf("saved network: %s\n", have ? saved.ssid : "(none)");
    switch (s.mode) {
        case Mode::Station: {
            char ssid[WIFI_SSID_MAX_LEN + 1], ip[16];
            int8_t rssi = 0;
            wifi_manager_sta_status(ssid, sizeof ssid, ip, sizeof ip, &rssi);
            c.printf("joined \"%s\", IP %s, RSSI %d dBm\n", ssid, ip, rssi);
            c.printf("test page: http://%s/%s\n", ip, g_mdns ? "  or  http://nerf.local/" : "");
            return hwtest::Result::Pass;
        }
        case Mode::Joining:
            c.printf("joining \"%s\"\n", s.joining);
            return hwtest::Result::Skip;
        case Mode::Setup:
            if (s.ble) c.printf("BLE provisioning: %s, proof of possession %s\n", g_ble_name, g_pop);
            if (s.portal)
                c.printf("setup Wi-Fi: %s-%s (open), %d phone(s) on it, page http://%s/\n", PORTAL_AP_SSID_PREFIX,
                         g_id, wifi_manager_ap_clients(), PORTAL_AP_IP);
            return hwtest::Result::Skip;
        default:
            c.printf("radio off (net.on turns it on)\n");
            return hwtest::Result::Skip;
    }
}

hwtest::Result cmd_scan(hwtest::Context& c) {
    Mode m = state().mode;
    if (m == Mode::Failed) {
        c.printf("the net module did not start\n");
        return hwtest::Result::Fail;
    }
    if (m == Mode::Off || m == Mode::Joining) {
        c.printf("radio %s: not scanning\n", m == Mode::Off ? "off" : "busy joining");
        return hwtest::Result::Skip;
    }
    wifi_ap_record_t* aps = nullptr;
    uint16_t n = 0;
    esp_err_t err = wifi_manager_scan(&aps, &n);
    if (err != ESP_OK) {
        c.printf("scan failed: %s\n", esp_err_to_name(err));
        return hwtest::Result::Fail;
    }
    for (uint16_t i = 0; i < n; ++i)
        c.printf("  %4d dBm  ch %2u  %.32s\n", aps[i].rssi, aps[i].primary,
                 reinterpret_cast<const char*>(aps[i].ssid));
    free(aps);
    c.printf("%u network(s) found\n", n);
    if (n == 0) c.printf("none found: check the antenna, or test where there is a network\n");
    return n ? hwtest::Result::Pass : hwtest::Result::Fail;
}

hwtest::Result cmd_forget(hwtest::Context& c) {
    esp_err_t err = wifi_creds_erase();
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
        c.printf("could not erase: %s\n", esp_err_to_name(err));
        return hwtest::Result::Fail;
    }
    // BLE provisioning also writes the Wi-Fi driver's own copy; clear it too.
    if (g_init_err == ESP_OK) esp_wifi_restore();
    c.printf("saved network erased; restarting into setup mode\n");
    wifi_manager_reboot_later(kRebootDelayMs);
    return hwtest::Result::Pass;
}

hwtest::Result cmd_setup(hwtest::Context& c) {
    if (g_init_err != ESP_OK) {
        c.printf("the net module did not start\n");
        return hwtest::Result::Fail;
    }
    if (web::started())
        c.printf("restarting into setup mode (the saved network is kept and used again on the next start)\n");
    else
        c.printf("opening setup mode: BLE %s (proof of possession %s)%s\n", g_ble_name, g_pop,
                 kPortal ? " and the setup Wi-Fi" : "");
    return post(Msg::Setup) ? hwtest::Result::Info : hwtest::Result::Fail;
}

hwtest::Result cmd_off(hwtest::Context& c) {
    if (g_init_err != ESP_OK) return hwtest::Result::Fail;
    c.printf("turning the radio off (Wi-Fi and Bluetooth); net.on turns it back on\n");
    return post(Msg::Off) ? hwtest::Result::Info : hwtest::Result::Fail;
}

hwtest::Result cmd_on(hwtest::Context& c) {
    if (g_init_err != ESP_OK) return hwtest::Result::Fail;
    c.printf("turning the radio on: joining the saved network, or setup mode\n");
    return post(Msg::On) ? hwtest::Result::Info : hwtest::Result::Fail;
}

}  // namespace

esp_err_t init() {
    // Status and commands first, so a failure below still shows on the console and on the page.
    hwtest::add_status("net", status);
    hwtest::add({"net.status", "", "Wi-Fi mode, network, IP and signal; passes when joined", cmd_status,
                 hwtest::kAuto});
    hwtest::add({"net.scan", "", "Scan for Wi-Fi networks (radio and antenna check); passes if any found", cmd_scan,
                 hwtest::kAuto});
    hwtest::add({"net.setup", "", "Open Wi-Fi setup now: BLE provisioning and the setup Wi-Fi", cmd_setup,
                 hwtest::kNone});
    hwtest::add({"net.off", "", "Turn the radio off (battery, or to test without radio noise)", cmd_off,
                 hwtest::kNone});
    hwtest::add({"net.on", "", "Turn the radio on again", cmd_on, hwtest::kNone});
    hwtest::add({"net.forget", "", "Erase the saved network and restart into setup mode", cmd_forget,
                 hwtest::kDestructive});

    esp_err_t err = wifi_manager_init();  // the driver only: the radio starts later, in net_task
    if (err == ESP_OK) {
        wifi_manager_device_id(g_id);
        snprintf(g_ble_name, sizeof g_ble_name, "NERF-%s", g_id);
        load_pop();
        err = esp_event_handler_register(NETWORK_PROV_EVENT, ESP_EVENT_ANY_ID, on_prov_event, nullptr);
    }
    if (err == ESP_OK) {
        esp_timer_create_args_t t = {};
        t.callback = setup_timer_cb;
        t.name = "net_setup";
        err = esp_timer_create(&t, &g_setup_timer);
    }
    if (err == ESP_OK) {
        g_queue = xQueueCreate(8, sizeof(Msg));
        if (!g_queue) err = ESP_ERR_NO_MEM;
    }
    // Core 0 with USB and Bluetooth; core 1 is for sound and LEDs. The first join waits up to ~15 s, here and not
    // in app_main.
    if (err == ESP_OK && xTaskCreatePinnedToCore(net_task, "net", 6144, nullptr, 3, nullptr, 0) != pdPASS)
        err = ESP_ERR_NO_MEM;

    g_init_err = err;
    if (err != ESP_OK) return err;  // mode stays "failed"; the radio never started
    set_mode(Mode::Off);
    post(Msg::Start);
    return ESP_OK;
}

}  // namespace net

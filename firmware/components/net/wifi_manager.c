/* Saved credentials, station join and the open setup AP. Ported from the kiln
 * bridge (esp32_c6/kiln_interface/main/wifi_manager.c); see wifi_manager.h for
 * what changed. The retry budget, the slow rejoin timer after the first IP and
 * the reboot-after-save helper are kept as they were. */

#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"

#include "esp_check.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "nvs.h"

#include "wifi_manager.h"

static const char *TAG = "wifi_mgr";

#define NVS_NAMESPACE "wifi_cfg"
#define NVS_KEY_SSID  "ssid"
#define NVS_KEY_PASS  "pass"

/* Roughly 15 seconds of trying before we give up and open the setup mode. */
#define STA_MAX_RETRIES   5
#define STA_JOIN_TIMEOUT  pdMS_TO_TICKS(15000)

#define BIT_STA_GOT_IP  BIT0
#define BIT_STA_FAILED  BIT1

static EventGroupHandle_t s_wifi_events;
static esp_netif_t       *s_netif_sta;
static esp_netif_t       *s_netif_ap;
static int                s_retries;

/* The retry budget above is for the first join, where giving up opens the
 * setup mode. Once joined, nothing is waiting on BIT_STA_FAILED, so giving up
 * would leave the board silently offline until power-cycled. After the first
 * IP, keep trying on a slow timer instead. */
#define STA_REJOIN_PERIOD_US  (5 * 1000000LL)
static volatile bool      s_sta_joined;
static esp_timer_handle_t s_rejoin_timer;

/* The setup AP runs in APSTA so that scanning works while it is being served.
 * That STA interface must not associate with anything on our behalf (the
 * provisioning manager drives it while setup is open), so the auto-reconnect
 * path is gated on this flag. */
static volatile bool s_sta_should_connect;

static void rejoin_cb(void *arg)
{
    (void)arg;
    if (s_sta_should_connect) {
        esp_wifi_connect();
    }
}

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (s_sta_should_connect) {
            esp_wifi_connect();
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        if (!s_sta_should_connect) {
            return;
        }
        const wifi_event_sta_disconnected_t *ev = data;
        if (s_sta_joined) {
            if (s_retries++ == 0) {
                ESP_LOGW(TAG, "lost the network (reason %d), retrying every %llds",
                         ev->reason, STA_REJOIN_PERIOD_US / 1000000);
            }
            esp_timer_start_once(s_rejoin_timer, STA_REJOIN_PERIOD_US);
        } else if (s_retries < STA_MAX_RETRIES) {
            s_retries++;
            ESP_LOGW(TAG, "disconnected (reason %d), retry %d/%d",
                     ev->reason, s_retries, STA_MAX_RETRIES);
            esp_wifi_connect();
        } else {
            ESP_LOGE(TAG, "giving up after %d attempts (last reason %d)",
                     STA_MAX_RETRIES, ev->reason);
            xEventGroupSetBits(s_wifi_events, BIT_STA_FAILED);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *ev = data;
        ESP_LOGI(TAG, "got ip " IPSTR, IP2STR(&ev->ip_info.ip));
        s_retries = 0;
        s_sta_joined = true;
        xEventGroupSetBits(s_wifi_events, BIT_STA_GOT_IP);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED) {
        const wifi_event_ap_staconnected_t *ev = data;
        ESP_LOGI(TAG, "client " MACSTR " joined the setup AP", MAC2STR(ev->mac));
    }
}

void wifi_manager_device_id(char *out)
{
    uint8_t mac[6] = { 0 };
    esp_efuse_mac_get_default(mac);
    snprintf(out, 5, "%02X%02X", mac[4], mac[5]);
}

esp_err_t wifi_manager_init(void)
{
    s_wifi_events = xEventGroupCreate();
    if (s_wifi_events == NULL) {
        return ESP_ERR_NO_MEM;
    }

    const esp_timer_create_args_t rejoin = { .callback = rejoin_cb, .name = "sta_rejoin" };
    ESP_RETURN_ON_ERROR(esp_timer_create(&rejoin, &s_rejoin_timer), TAG, "timer");

    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif");
    /* Another module may have created the default loop already. */
    esp_err_t err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "event loop: %s", esp_err_to_name(err));
        return err;
    }

    s_netif_sta = esp_netif_create_default_wifi_sta();
    s_netif_ap  = esp_netif_create_default_wifi_ap();
    if (s_netif_sta == NULL || s_netif_ap == NULL) {
        return ESP_ERR_NO_MEM;
    }

    /* The router's client list and DHCP show the board as nerf-XXXX. */
    char id[5], host[16];
    wifi_manager_device_id(id);
    snprintf(host, sizeof(host), "nerf-%s", id);
    esp_netif_set_hostname(s_netif_sta, host);

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&cfg), TAG, "esp_wifi_init");

    ESP_RETURN_ON_ERROR(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, NULL, NULL), TAG, "wifi events");
    ESP_RETURN_ON_ERROR(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi_event, NULL, NULL), TAG, "ip events");

    /* Credentials live in our own NVS namespace, not in the Wi-Fi driver copy.
     * (Earlier firmware's BLE provisioning also wrote the driver copy; we ignore it.) */
    return esp_wifi_set_storage(WIFI_STORAGE_RAM);
}

esp_err_t wifi_creds_load(wifi_creds_t *out)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs);
    if (err != ESP_OK) {
        return err;
    }

    memset(out, 0, sizeof(*out));

    size_t len = sizeof(out->ssid);
    err = nvs_get_str(nvs, NVS_KEY_SSID, out->ssid, &len);
    if (err == ESP_OK) {
        len = sizeof(out->pass);
        err = nvs_get_str(nvs, NVS_KEY_PASS, out->pass, &len);
        /* An open network is stored with an empty password. */
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            out->pass[0] = 0;
            err = ESP_OK;
        }
    }

    nvs_close(nvs);

    if (err == ESP_OK && out->ssid[0] == 0) {
        err = ESP_ERR_NVS_NOT_FOUND;
    }
    return err;
}

esp_err_t wifi_creds_save(const wifi_creds_t *creds)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        return err;
    }

    err = nvs_set_str(nvs, NVS_KEY_SSID, creds->ssid);
    if (err == ESP_OK) {
        err = nvs_set_str(nvs, NVS_KEY_PASS, creds->pass);
    }
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }

    nvs_close(nvs);
    return err;
}

esp_err_t wifi_creds_erase(void)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        return err;
    }

    /* erase_all rather than per-key, so a half-written pair cannot survive. */
    err = nvs_erase_all(nvs);
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }

    nvs_close(nvs);
    return err;
}

esp_err_t wifi_manager_connect_sta(const wifi_creds_t *creds)
{
    wifi_config_t wc = { 0 };
    strlcpy((char *)wc.sta.ssid, creds->ssid, sizeof(wc.sta.ssid));
    strlcpy((char *)wc.sta.password, creds->pass, sizeof(wc.sta.password));
    /* Accept anything from open upward; the AP decides what it actually offers. */
    wc.sta.threshold.authmode = WIFI_AUTH_OPEN;

    s_retries = 0;
    s_sta_joined = false;
    s_sta_should_connect = true;
    xEventGroupClearBits(s_wifi_events, BIT_STA_GOT_IP | BIT_STA_FAILED);

    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err == ESP_OK) {
        err = esp_wifi_set_config(WIFI_IF_STA, &wc);
    }
    if (err == ESP_OK) {
        err = esp_wifi_start();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "could not start the station: %s", esp_err_to_name(err));
        s_sta_should_connect = false;
        return err;
    }

    ESP_LOGI(TAG, "joining \"%s\"...", creds->ssid);

    EventBits_t bits = xEventGroupWaitBits(s_wifi_events,
                                           BIT_STA_GOT_IP | BIT_STA_FAILED,
                                           pdFALSE, pdFALSE, STA_JOIN_TIMEOUT);

    if (bits & BIT_STA_GOT_IP) {
        return ESP_OK;
    }

    if (!(bits & BIT_STA_FAILED)) {
        ESP_LOGE(TAG, "timed out joining \"%s\"", creds->ssid);
    }

    /* Stop the retry loop before the caller reconfigures the interface. */
    s_sta_should_connect = false;
    esp_wifi_disconnect();
    return ESP_FAIL;
}

esp_err_t wifi_manager_start_portal_ap(void)
{
    char id[5];
    wifi_manager_device_id(id);

    wifi_config_t wc = { 0 };
    int n = snprintf((char *)wc.ap.ssid, sizeof(wc.ap.ssid), "%s-%s", PORTAL_AP_SSID_PREFIX, id);
    wc.ap.ssid_len       = (uint8_t)n;
    wc.ap.channel        = 1;
    wc.ap.max_connection = 4;
    wc.ap.authmode       = WIFI_AUTH_OPEN;  /* open, so the captive portal pops up */

    s_sta_should_connect = false;

    /* APSTA, not AP: esp_wifi_scan_start needs a started STA interface. */
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_APSTA), TAG, "mode");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &wc), TAG, "ap config");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "start");

    ESP_LOGI(TAG, "setup AP \"%s\" is up -- browse to http://%s/",
             (char *)wc.ap.ssid, PORTAL_AP_IP);
    return ESP_OK;
}

esp_err_t wifi_manager_stop(void)
{
    s_sta_should_connect = false;
    s_sta_joined = false;
    if (s_rejoin_timer) {
        esp_timer_stop(s_rejoin_timer);
    }
    esp_err_t err = esp_wifi_stop();
    return (err == ESP_ERR_WIFI_NOT_INIT) ? ESP_OK : err;
}

bool wifi_manager_sta_joined(void)
{
    return s_sta_joined;
}

int wifi_manager_ap_clients(void)
{
    wifi_sta_list_t list;
    if (esp_wifi_ap_get_sta_list(&list) != ESP_OK) {
        return 0;
    }
    return list.num;
}

esp_err_t wifi_manager_scan(wifi_ap_record_t **records, uint16_t *count)
{
    *records = NULL;
    *count = 0;

    wifi_scan_config_t scan = {
        .show_hidden = false,
        .scan_type   = WIFI_SCAN_TYPE_ACTIVE,
        .scan_time   = { .active = { .min = 100, .max = 300 } },
    };

    esp_err_t err = esp_wifi_scan_start(&scan, true);  /* blocking */
    if (err != ESP_OK) {
        return err;
    }

    uint16_t found = 0;
    err = esp_wifi_scan_get_ap_num(&found);
    if (err != ESP_OK || found == 0) {
        return err;
    }

    /* Cap it: the dropdown does not need 60 entries and the JSON has to fit. */
    if (found > 24) {
        found = 24;
    }

    wifi_ap_record_t *buf = calloc(found, sizeof(wifi_ap_record_t));
    if (buf == NULL) {
        esp_wifi_clear_ap_list();
        return ESP_ERR_NO_MEM;
    }

    err = esp_wifi_scan_get_ap_records(&found, buf);
    if (err != ESP_OK) {
        free(buf);
        return err;
    }

    *records = buf;
    *count = found;
    return ESP_OK;
}

void wifi_manager_sta_status(char *ssid, size_t ssid_len, char *ip, size_t ip_len, int8_t *rssi)
{
    if (ssid && ssid_len) {
        ssid[0] = 0;
    }
    if (ip && ip_len) {
        strlcpy(ip, "0.0.0.0", ip_len);
    }
    if (rssi) {
        *rssi = 0;
    }

    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        if (ssid && ssid_len) {
            strlcpy(ssid, (const char *)ap.ssid, ssid_len);
        }
        if (rssi) {
            *rssi = ap.rssi;
        }
    }

    esp_netif_ip_info_t info;
    if (s_netif_sta && esp_netif_get_ip_info(s_netif_sta, &info) == ESP_OK && ip && ip_len) {
        snprintf(ip, ip_len, IPSTR, IP2STR(&info.ip));
    }
}

static void reboot_cb(void *arg)
{
    (void)arg;
    ESP_LOGW(TAG, "restarting");
    esp_restart();
}

void wifi_manager_reboot_later(uint32_t delay_ms)
{
    const esp_timer_create_args_t args = {
        .callback = reboot_cb,
        .name     = "reboot",
    };
    esp_timer_handle_t t;
    if (esp_timer_create(&args, &t) == ESP_OK) {
        esp_timer_start_once(t, (uint64_t)delay_ms * 1000);
    } else {
        esp_restart();
    }
}

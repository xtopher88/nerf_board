#pragma once

/* Saved credentials, station join and the open setup AP. Ported from the kiln
 * bridge (esp32_c6/kiln_interface/main/wifi_manager.h). Changes: Nerf names,
 * errors returned instead of aborting, stop(), a device ID shared by every
 * name the board shows, and a DHCP host name. Private to the net component. */

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#include "esp_err.h"
#include "esp_wifi.h"
#include "esp_netif.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WIFI_SSID_MAX_LEN 32
#define WIFI_PASS_MAX_LEN 64

/* SSID the device advertises when it needs to be provisioned. */
#define PORTAL_AP_SSID_PREFIX "NERF-Setup"
#define PORTAL_AP_IP          "192.168.4.1"

typedef struct {
    char ssid[WIFI_SSID_MAX_LEN + 1];
    char pass[WIFI_PASS_MAX_LEN + 1];
} wifi_creds_t;

/* Brings up netif, the default event loop and the Wi-Fi driver. Call once.
 * Does not start the radio. */
esp_err_t wifi_manager_init(void);

/* Four hex digits from the base MAC, e.g. "A1B2". The same in the BLE name,
 * the setup AP name and the host name. out must hold 5 bytes. */
void wifi_manager_device_id(char *out);

/* NVS-backed credential storage (namespace "wifi_cfg"). */
esp_err_t wifi_creds_load(wifi_creds_t *out);
esp_err_t wifi_creds_save(const wifi_creds_t *creds);
esp_err_t wifi_creds_erase(void);

/* Blocks until associated + DHCP lease, or until the retry budget is spent.
 * Returns ESP_OK on success, ESP_FAIL if the network could not be joined.
 * After the first IP a lost network is retried every 5 s, for ever. */
esp_err_t wifi_manager_connect_sta(const wifi_creds_t *creds);

/* Starts the provisioning AP. Uses APSTA so scanning stays available. */
esp_err_t wifi_manager_start_portal_ap(void);

/* Stops the radio (esp_wifi_stop) and the rejoin timer. */
esp_err_t wifi_manager_stop(void);

/* True once the station has had an IP in this session. */
bool wifi_manager_sta_joined(void);

/* Phones connected to the setup AP. */
int wifi_manager_ap_clients(void);

/* Active scan. Caller frees *records with free(). Safe to call from the portal. */
esp_err_t wifi_manager_scan(wifi_ap_record_t **records, uint16_t *count);

/* Populates the fields the status reports on. */
void wifi_manager_sta_status(char *ssid, size_t ssid_len, char *ip, size_t ip_len, int8_t *rssi);

/* Schedules esp_restart() after delay_ms, so an HTTP response can be flushed first. */
void wifi_manager_reboot_later(uint32_t delay_ms);

#ifdef __cplusplus
}
#endif

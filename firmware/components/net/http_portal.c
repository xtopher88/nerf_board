/* The Wi-Fi setup portal served on the setup AP. Ported from the kiln bridge
 * (esp32_c6/kiln_interface/main/http_portal.c). Changes: portal_server_stop(),
 * pinned to core 0, and the page names Nerf. */

#include <ctype.h>
#include <string.h>
#include <stdlib.h>

#include "esp_log.h"
#include "esp_http_server.h"

#include "portal.h"
#include "wifi_manager.h"

static const char *TAG = "portal";

/* main/www/portal.html, baked into the binary by EMBED_TXTFILES. */
extern const char portal_html_start[] asm("_binary_portal_html_start");
extern const char portal_html_end[]   asm("_binary_portal_html_end");

/* Decodes application/x-www-form-urlencoded in place: %XX escapes and
 * "+" as space. Returns the decoded length. */
static size_t url_decode(char *s)
{
    char *out = s;
    for (const char *in = s; *in; in++) {
        if (*in == '+') {
            *out++ = ' ';
        } else if (*in == '%' && isxdigit((unsigned char)in[1]) && isxdigit((unsigned char)in[2])) {
            char hex[3] = { in[1], in[2], 0 };
            *out++ = (char)strtol(hex, NULL, 16);
            in += 2;
        } else {
            *out++ = *in;
        }
    }
    *out = 0;
    return (size_t)(out - s);
}

/* Appends src to dst as a JSON string body, escaping what RFC 8259 requires.
 * SSIDs are arbitrary bytes, so this cannot be skipped. */
static void json_escape(char *dst, size_t dst_len, const char *src)
{
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)src; *p && o + 7 < dst_len; p++) {
        if (*p == '"' || *p == '\\') {
            dst[o++] = '\\';
            dst[o++] = (char)*p;
        } else if (*p < 0x20) {
            o += (size_t)snprintf(dst + o, dst_len - o, "\\u%04x", *p);
        } else {
            dst[o++] = (char)*p;
        }
    }
    dst[o] = 0;
}

static esp_err_t root_get(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, portal_html_start,
                           portal_html_end - portal_html_start - 1);
}

static esp_err_t scan_get(httpd_req_t *req)
{
    wifi_ap_record_t *aps = NULL;
    uint16_t count = 0;

    esp_err_t err = wifi_manager_scan(&aps, &count);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "scan failed: %s", esp_err_to_name(err));
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "[]");
    }

    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr_chunk(req, "[");

    char escaped[4 * WIFI_SSID_MAX_LEN + 1];
    char item[4 * WIFI_SSID_MAX_LEN + 64];
    bool first = true;

    for (uint16_t i = 0; i < count; i++) {
        /* wifi_ap_record_t.ssid is 33 bytes and may not be NUL-terminated. */
        char ssid[WIFI_SSID_MAX_LEN + 1];
        memcpy(ssid, aps[i].ssid, WIFI_SSID_MAX_LEN);
        ssid[WIFI_SSID_MAX_LEN] = 0;

        if (ssid[0] == 0) {
            continue;  /* hidden network, nothing to show in the dropdown */
        }

        json_escape(escaped, sizeof(escaped), ssid);
        int n = snprintf(item, sizeof(item),
                         "%s{\"ssid\":\"%s\",\"rssi\":%d,\"open\":%s}",
                         first ? "" : ",", escaped, aps[i].rssi,
                         aps[i].authmode == WIFI_AUTH_OPEN ? "true" : "false");
        httpd_resp_send_chunk(req, item, n);
        first = false;
    }

    free(aps);

    httpd_resp_sendstr_chunk(req, "]");
    return httpd_resp_send_chunk(req, NULL, 0);
}

static esp_err_t connect_post(httpd_req_t *req)
{
    /* ssid=<32 encoded> & pass=<64 encoded>, worst case 3 bytes per char. */
    char body[3 * (WIFI_SSID_MAX_LEN + WIFI_PASS_MAX_LEN) + 32];

    if (req->content_len >= sizeof(body)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "form too large");
        return ESP_FAIL;
    }

    int received = 0;
    while (received < req->content_len) {
        int n = httpd_req_recv(req, body + received, req->content_len - received);
        if (n <= 0) {
            return ESP_FAIL;
        }
        received += n;
    }
    body[received] = 0;

    wifi_creds_t creds = { 0 };
    if (httpd_query_key_value(body, "ssid", creds.ssid, sizeof(creds.ssid)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "no ssid");
        return ESP_FAIL;
    }
    /* An open network legitimately has no password field. */
    if (httpd_query_key_value(body, "pass", creds.pass, sizeof(creds.pass)) != ESP_OK) {
        creds.pass[0] = 0;
    }

    url_decode(creds.ssid);
    url_decode(creds.pass);

    if (creds.ssid[0] == 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty ssid");
        return ESP_FAIL;
    }

    esp_err_t err = wifi_creds_save(&creds);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "could not save credentials: %s", esp_err_to_name(err));
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "nvs write failed");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "saved credentials for \"%s\", restarting", creds.ssid);

    httpd_resp_set_type(req, "text/html");
    httpd_resp_sendstr(req,
        "<!doctype html><meta charset=utf-8>"
        "<meta name=viewport content=\"width=device-width,initial-scale=1\">"
        "<style>body{font:16px system-ui;margin:0;display:grid;place-items:center;"
        "height:100vh;background:#0f1720;color:#e6edf3;text-align:center;padding:24px}"
        "h1{font-size:20px;margin:0 0 8px}p{margin:0;color:#8b98a5;max-width:34ch}</style>"
        "<div><h1>Saved</h1><p>Restarting and joining your network. "
        "This setup network will disappear in a few seconds.</p></div>");

    /* Give lwIP time to flush the response before the reset. */
    wifi_manager_reboot_later(1500);
    return ESP_OK;
}

/* Everything we do not serve becomes a redirect to the portal root. This is
 * what makes the "Sign in to Wi-Fi network" sheet appear: iOS, Android and
 * Windows each probe a well-known URL and treat a non-expected reply as a
 * captive portal. */
static esp_err_t redirect_to_portal(httpd_req_t *req, httpd_err_code_t err)
{
    (void)err;
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://" PORTAL_AP_IP "/");
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_send(req, NULL, 0);
    return ESP_OK;
}

static httpd_handle_t s_server;

esp_err_t portal_server_start(void)
{
    if (s_server != NULL) {
        return ESP_OK;
    }

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.max_uri_handlers = 8;
    cfg.stack_size       = 6144;   /* scan + JSON assembly */
    cfg.lru_purge_enable = true;   /* phones open several probe sockets at once */
    cfg.core_id          = 0;      /* core 1 is for sound and LEDs */

    httpd_handle_t server = NULL;
    esp_err_t err = httpd_start(&server, &cfg);
    if (err != ESP_OK) {
        return err;
    }

    const httpd_uri_t root    = { .uri = "/",        .method = HTTP_GET,  .handler = root_get };
    const httpd_uri_t scan    = { .uri = "/scan",    .method = HTTP_GET,  .handler = scan_get };
    const httpd_uri_t connect = { .uri = "/connect", .method = HTTP_POST, .handler = connect_post };

    httpd_register_uri_handler(server, &root);
    httpd_register_uri_handler(server, &scan);
    httpd_register_uri_handler(server, &connect);
    httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, redirect_to_portal);

    s_server = server;
    ESP_LOGI(TAG, "provisioning portal listening on http://%s/", PORTAL_AP_IP);
    return ESP_OK;
}

void portal_server_stop(void)
{
    if (s_server != NULL) {
        httpd_stop(s_server);
        s_server = NULL;
    }
}

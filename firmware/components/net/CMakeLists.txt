# Wi-Fi setup (kiln-style captive portal) and the hardware test web page. See README.md.
# Managed dependency (mdns) is in idf_component.yml.
#
# Off by default (CONFIG_NERF_NET_WIFI, Kconfig): then nothing here is compiled and main does not call net::init().
if(CONFIG_NERF_NET_WIFI)
    set(NET_SRCS "net.cpp" "web.cpp" "wifi_manager.c" "captive_dns.c" "http_portal.c")
    # Baked into the binary as _binary_<name>_html_{start,end}, so the pages stay real .html files.
    set(NET_EMBED "www/portal.html" "www/test.html")
else()
    set(NET_SRCS "")
    set(NET_EMBED "")
endif()

idf_component_register(
    SRCS ${NET_SRCS}
    INCLUDE_DIRS "include"
    PRIV_REQUIRES nerf_core esp_wifi esp_netif esp_event esp_http_server esp_timer nvs_flash lwip
    EMBED_TXTFILES ${NET_EMBED})

# Wi-Fi setup (BLE provisioning + kiln-style captive portal) and the hardware test web page. See README.md.
# Managed dependencies (network_provisioning, mdns) are in idf_component.yml.
idf_component_register(
    SRCS "net.cpp" "web.cpp" "wifi_manager.c" "captive_dns.c" "http_portal.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES nerf_core esp_wifi esp_netif esp_event esp_http_server esp_timer nvs_flash lwip bt
    # Baked into the binary as _binary_<name>_html_{start,end}, so the pages stay real .html files.
    EMBED_TXTFILES "www/portal.html" "www/test.html")

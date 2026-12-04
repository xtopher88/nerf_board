#pragma once

/* The Wi-Fi setup portal on the setup AP (192.168.4.1). Serves the scan and
 * apply page and redirects every unknown URL to it, so captive-portal
 * detection on phones and laptops lands somewhere useful. Saving the form
 * writes the credentials and reboots. Private to the net component. */

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t portal_server_start(void);
void portal_server_stop(void);

#ifdef __cplusplus
}
#endif

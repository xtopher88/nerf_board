#pragma once

/* Ported unchanged from the kiln bridge (esp32_c6/kiln_interface). */

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A deliberately minimal DNS server that answers every A query with the
 * portal address. Phones use this to detect a captive portal and pop the
 * sign-in sheet automatically. Only meaningful while the setup AP is up. */
esp_err_t captive_dns_start(void);
void captive_dns_stop(void);

#ifdef __cplusplus
}
#endif

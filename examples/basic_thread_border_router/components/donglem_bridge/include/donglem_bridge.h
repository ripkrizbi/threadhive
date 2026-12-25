#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "esp_netif.h"
#include "esp_eth.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * First bridge milestone:
 *
 *   Ethernet L2 ---\
 *                   BR0 --- L3 infrastructure/backbone
 *   SoftAP L2 -----/
 *
 * Only DONGLEM_WIFI_MODE_AP uses this path for now.
 * STA and STA_AP remain on the existing implementation.
 */

/* Capture desired topology once, before infrastructure startup. */
esp_err_t donglem_bridge_configure(void);
bool donglem_bridge_should_start(void);
/* True only after BR0 construction is complete; independent of saved NVS. */
bool donglem_bridge_is_active(void);

esp_err_t donglem_bridge_prepare(esp_netif_t *eth_netif, esp_eth_handle_t eth_handle);

esp_err_t donglem_bridge_start_wifi(void);

esp_netif_t *donglem_bridge_get_netif(void);

#ifdef __cplusplus
}
#endif

void donglem_bridge_quiesce(void);

/*
 * SPDX-FileCopyrightText: 2026 ThreadHive contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/* ESP-IDF events and DHCP status: accepted and ignored. */
#include "esp_event.h"
#include "esp_netif.h"

esp_event_base_t const IP_EVENT = "IP";
esp_event_base_t WIFI_EVENT = "WIFI";

esp_err_t esp_event_handler_register(esp_event_base_t base, int32_t id, esp_event_handler_t handler, void *arg)
{
    return ESP_OK;
}

esp_err_t esp_event_handler_unregister(esp_event_base_t base, int32_t id, esp_event_handler_t handler)
{
    return ESP_OK;
}

esp_err_t esp_netif_dhcpc_get_status(esp_netif_t *netif, esp_netif_dhcp_status_t *status)
{
    *status = 0;
    return ESP_OK;
}

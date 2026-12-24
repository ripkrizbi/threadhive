#pragma once

// Private adapter for the exact classic ESP32 archive checked by check_idf61.py.
// The port owns the raw ICMPv6 PCB, status callback and multicast listeners.
// otBorderRoutingInit alone would leave these attached to the old interface.
#include "esp_netif_net_stack.h"
#include "openthread/border_routing.h"
#include "openthread/dnssd_server.h"
#include <stddef.h>

#if !CONFIG_IDF_TARGET_ESP32 || !CONFIG_ESPTOOLPY_FLASHSIZE_16MB || CONFIG_AUTO_UPDATE_RCP || CONFIG_OPENTHREAD_RCP_COMMAND
#error ThreadHive requires classic ESP32, 16 MiB and external RCP without firmware update
#endif
#if !CONFIG_ESP_NETIF_BRIDGE_EN || CONFIG_LWIP_NUM_NETIF_CLIENT_DATA != 1 || CONFIG_MDNS_MAX_INTERFACES != 4
#error ThreadHive requires native bridge, one extra lwIP slot and four mDNS interfaces
#endif

_Static_assert(sizeof(fd_set) == 8 &&
               offsetof(esp_openthread_mainloop_context_t, error_fds) == 16 &&
               offsetof(esp_openthread_mainloop_context_t, max_fd) == 24,
               "ESP32 resolver archive requires 64-bit FD sets");

extern esp_err_t esp_openthread_infra_if_init(void *lwip_netif);
extern esp_err_t esp_openthread_infra_if_deinit(void);
extern esp_err_t esp_openthread_multicast_router_init(void);
extern void esp_openthread_multicast_router_deinit(void);
extern esp_err_t nat64_remove_all_sessions(void);

// Caller holds the OT lock. The SDK documents the setter as pre-OT-init.
// In this pin it is a pointer store. Only change it with no infra PCB bound.
// This private ABI exception needs hardware qualification before promotion.
static esp_err_t bind_infrastructure(otInstance *instance, esp_netif_t *target,
                                     esp_netif_t *bound)
{
    if (target == bound) {
        return otBorderRoutingSetEnabled(instance, true) == OT_ERROR_NONE ? ESP_OK : ESP_FAIL;
    }
    void *impl = esp_netif_get_netif_impl(target);
    if (!impl) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!bound) {
        esp_openthread_set_backbone_netif(target);
        return esp_openthread_border_router_init();
    }
    esp_openthread_multicast_router_deinit();
    esp_err_t err = esp_openthread_infra_if_deinit();
    if (err != ESP_OK) {
        return err;
    }
    esp_openthread_set_backbone_netif(target);
    err = esp_openthread_infra_if_init(impl);
    if (err == ESP_OK) {
        err = esp_openthread_multicast_router_init();
    }
    if (err != ESP_OK) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(otBorderRoutingSetEnabled(instance, false));
    }
    return err;
}

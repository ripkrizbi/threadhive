#pragma once

// Private adapter for the exact classic ESP32 archive checked by check_idf61.py.
// The port owns the raw ICMPv6 PCB, status callback and multicast listeners.
// otBorderRoutingInit alone would leave these attached to the old interface.
#include "esp_netif_net_stack.h"
#include "openthread/border_routing.h"
#include "openthread/dnssd_server.h"
#include "openthread/backbone_router_ftd.h"
#include "openthread/instance.h"
#include <stddef.h>
#include "lwip/netif.h"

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
extern struct netif *nat64_netif_get(void);
extern esp_err_t esp_border_router_turn_off_nat64_netif(void);
extern void esp_openthread_route_table_clear(void);
extern void esp_openthread_multicast_forwarding_set_enabled(bool enabled);

// One registration in esp_openthread_border_router_init in the pinned archive.
// Capture its otherwise-private address without modifying the archive. Other
// SDK/application callbacks pass through unchanged. All access holds the OT lock.
static bool s_capture_br_callback;
static otStateChangedCallback s_br_callback;
static void *s_br_callback_context;
static bool s_br_callback_registered;
static bool s_multicast_ready;
static esp_err_t s_nat64_bind_error;
extern esp_err_t __real_nat64_init(void);

esp_err_t __wrap_nat64_init(void)
{
    s_nat64_bind_error = __real_nat64_init();
    return s_nat64_bind_error;
}

extern otError __real_otSetStateChangedCallback(otInstance *, otStateChangedCallback, void *);

otError __wrap_otSetStateChangedCallback(otInstance *instance, otStateChangedCallback callback, void *context)
{
    if (s_capture_br_callback && s_br_callback) {
        return OT_ERROR_INVALID_STATE;
    }
    otError err = __real_otSetStateChangedCallback(instance, callback, context);
    if (s_capture_br_callback && err == OT_ERROR_NONE) {
        s_br_callback = callback;
        s_br_callback_context = context;
        s_br_callback_registered = true;
    }
    return err;
}

static esp_err_t clear_nat64_sessions(void *unused)
{
    return nat64_remove_all_sessions();
}

// Called only by the manager with exactly one acquisition of both OT locks.
// Keep the outer lock: notifier callbacks/other OT callers cannot run. Release
// only the task lock: lwIP packets already queued may need it to finish. The
// synchronous RPC is also a FIFO barrier for previously queued multicast probes.
// Never run a port wrapper (which releases the task lock itself) inside this RPC.
static esp_err_t suspend_infrastructure(otInstance *instance)
{
    if (s_br_callback_registered) {
        otRemoveStateChangeCallback(instance, s_br_callback, s_br_callback_context);
        s_br_callback_registered = false;
    }
    otBackboneRouterSetMulticastListenerCallback(instance, NULL, NULL);
    esp_openthread_multicast_forwarding_set_enabled(false);
    otDnssdUpstreamQuerySetEnabled(instance, false);
    // SetEnabled(false) returns INVALID_STATE before the first infra init.
    // That is already disabled, not a binding fault on autonomous cold boot.
    otError routing_err = OT_ERROR_NONE;
    if (otBorderRoutingGetState(instance) != OT_BORDER_ROUTING_STATE_UNINITIALIZED) {
        routing_err = otBorderRoutingSetEnabled(instance, false);
    }
    esp_border_router_turn_off_nat64_netif();
    esp_openthread_task_switching_lock_release();
    esp_err_t err = esp_netif_tcpip_exec(clear_nat64_sessions, NULL);
    esp_openthread_task_switching_lock_acquire(portMAX_DELAY);
    esp_openthread_route_table_clear();
    if (s_multicast_ready) {
        // Both callback sources are detached and older lwIP work has drained.
        // Never repeat deinit after a partial init (archive may already free).
        esp_openthread_multicast_router_deinit();
        s_multicast_ready = false;
    }
    return routing_err == OT_ERROR_NONE ? err : ESP_FAIL;
}

static esp_err_t bind_infrastructure(otInstance *instance, esp_netif_t *target,
                                     esp_netif_t *bound)
{
    void *impl = esp_netif_get_netif_impl(target);
    if (!impl) {
        return ESP_ERR_INVALID_STATE;
    }
    // Also remove routes learned while the old interface was suspended.
    esp_openthread_route_table_clear();
    esp_err_t err;
    if (!bound) {
        esp_openthread_set_backbone_netif(target);
        s_capture_br_callback = true;
        err = esp_openthread_border_router_init();
        s_capture_br_callback = false;
        if (err == ESP_OK && !s_br_callback_registered) {
            err = ESP_ERR_INVALID_STATE;
        }
    } else {
        if (target != bound) {
            err = esp_openthread_infra_if_deinit();
            if (err != ESP_OK) {
                return err;
            }
            esp_openthread_set_backbone_netif(target);
            err = esp_openthread_infra_if_init(impl);
        } else {
            err = otBorderRoutingSetEnabled(instance, true) == OT_ERROR_NONE ? ESP_OK : ESP_FAIL;
        }
        if (err == ESP_OK) {
            // Reinstalling the listener callback replays the OT listener table,
            // including on recovery of the same Ethernet/STA interface.
            err = esp_openthread_multicast_router_init();
        }
    }
    if (err != ESP_OK) {
        return err;
    }
    s_multicast_ready = true;
    if (!s_br_callback_registered) {
        if (__real_otSetStateChangedCallback(instance, s_br_callback, s_br_callback_context) != OT_ERROR_NONE) {
            return ESP_FAIL;
        }
        s_br_callback_registered = true;
    }
    // Run the archive's own lazy NAT64 initialization so its private initialized
    // flag stays consistent. Direct nat64_init here would leave that flag false
    // and a later callback could initialize an already-up netif a second time.
    s_nat64_bind_error = ESP_OK;
    s_br_callback(0, s_br_callback_context);
    if (s_nat64_bind_error != ESP_OK) {
        return s_nat64_bind_error;
    }
    otIp6Prefix prefix;
    if (otBorderRoutingGetNat64Prefix(instance, &prefix) == OT_ERROR_NONE &&
        !netif_is_up(nat64_netif_get())) {
        return ESP_FAIL;
    }
    return ESP_OK;
}

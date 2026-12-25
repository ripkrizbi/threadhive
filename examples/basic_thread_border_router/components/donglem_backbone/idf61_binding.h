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
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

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

// The archive frees its multicast raw PCBs without clearing the pointers, then
// walks its listener lists. It decides whether to use a PCB from the lwIP
// backbone netif, which it never clears. Report "no backbone" to the archive
// whenever the PCBs are not alive: MLD input is ignored and leaving a group
// during teardown sends nothing. This also covers the first bind, when the
// netif is already set but no PCB exists yet.
//
// The value must change in the same lwIP callback that creates or frees the
// PCBs. A separate callback would leave a gap in which queued input can run.
// The archive's callback is private, so substitute the one it passes to
// esp_netif_tcpip_exec, only for the task inside the init/deinit call.
typedef struct {
    esp_netif_callback_fn fn;
    void *ctx;
    bool init;
} multicast_lwip_call_t;

static volatile bool s_multicast_pcbs_alive; // Written in the lwIP context only.
static TaskHandle_t volatile s_multicast_call_task;
static bool s_multicast_call_init;

extern struct netif *__real_esp_openthread_get_lwip_backbone_netif(void);
extern esp_err_t __real_esp_openthread_multicast_router_init(void);
extern void __real_esp_openthread_multicast_router_deinit(void);
extern esp_err_t __real_esp_netif_tcpip_exec(esp_netif_callback_fn fn, void *ctx);

struct netif *__wrap_esp_openthread_get_lwip_backbone_netif(void)
{
    return s_multicast_pcbs_alive ? __real_esp_openthread_get_lwip_backbone_netif() : NULL;
}

static esp_err_t multicast_lwip_call(void *arg)
{
    multicast_lwip_call_t *call = (multicast_lwip_call_t *)arg;
    // Init creates both PCBs before it reads the netif. Deinit frees them
    // before it reads the netif. No other lwIP work runs inside this callback.
    s_multicast_pcbs_alive = call->init;
    esp_err_t err = call->fn(call->ctx);
    if (err != ESP_OK) {
        s_multicast_pcbs_alive = false; // Failed init already freed the PCBs.
    }
    return err;
}

esp_err_t __wrap_esp_netif_tcpip_exec(esp_netif_callback_fn fn, void *ctx)
{
    TaskHandle_t owner = s_multicast_call_task;
    if (!owner || owner != xTaskGetCurrentTaskHandle()) {
        return __real_esp_netif_tcpip_exec(fn, ctx);
    }
    multicast_lwip_call_t call = {.fn = fn, .ctx = ctx, .init = s_multicast_call_init};
    return __real_esp_netif_tcpip_exec(multicast_lwip_call, &call);
}

// Both calls hold the outer OT lock, so there is one owner at a time.
esp_err_t __wrap_esp_openthread_multicast_router_init(void)
{
    s_multicast_call_init = true;
    s_multicast_call_task = xTaskGetCurrentTaskHandle();
    esp_err_t err = __real_esp_openthread_multicast_router_init();
    s_multicast_call_task = NULL;
    return err;
}

void __wrap_esp_openthread_multicast_router_deinit(void)
{
    s_multicast_call_init = false;
    s_multicast_call_task = xTaskGetCurrentTaskHandle();
    __real_esp_openthread_multicast_router_deinit();
    s_multicast_call_task = NULL;
}

// The Backbone Router service follows the backbone. Withdraw it when there is
// none, so another Backbone Router can take over and this one does not accept
// multicast registrations it cannot serve. This changes Thread Network Data
// only, never the role, attachment or dataset.
static void withdraw_backbone_router(otInstance *instance)
{
    otBackboneRouterSetEnabled(instance, false);
}

// Withdrawing clears the listener table, so a new sequence number is needed to
// make devices register again. It also guarantees a Network Data change. With
// identical data OpenThread never re-evaluates the state and stays Secondary.
static esp_err_t advance_backbone_router_sequence(otInstance *instance)
{
    if (otBackboneRouterGetState(instance) != OT_BACKBONE_ROUTER_STATE_DISABLED) {
        return ESP_OK; // Direct interface change: keep the service and its listeners.
    }
    otBackboneRouterConfig config;
    otBackboneRouterGetConfig(instance, &config);
    switch (config.mSequenceNumber) { // As in OpenThread's Local::IncrementSequenceNumber.
    case 126:
    case 127:
        config.mSequenceNumber = 0;
        break;
    case 254:
    case 255:
        config.mSequenceNumber = 128;
        break;
    default:
        config.mSequenceNumber++;
        break;
    }
    return otBackboneRouterSetConfig(instance, &config) == OT_ERROR_NONE ? ESP_OK : ESP_FAIL;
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
    err = advance_backbone_router_sequence(instance);
    if (err != ESP_OK) {
        return err;
    }
    // Registration does not replay events missed while detached or before the
    // first bind. Replay the two the archive acts on. The netif event is its only
    // path to enable the Backbone Router. The Backbone Router event restores
    // forwarding and probes listeners if this device is already Primary.
    // Either call also runs the archive's own lazy NAT64 initialization, keeping
    // its private initialized flag consistent. Direct nat64_init here would leave
    // that flag false and a later callback could initialize an up netif again.
    s_nat64_bind_error = ESP_OK;
    s_br_callback(OT_CHANGED_THREAD_NETIF_STATE | OT_CHANGED_THREAD_BACKBONE_ROUTER_STATE,
                  s_br_callback_context);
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

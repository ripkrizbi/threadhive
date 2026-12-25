#include "donglem_backbone.h"
#include "donglem_network_config.h"
#include "donglem_bridge.h"

#include <stdbool.h>
#include <stdlib.h>
#include <stdatomic.h>

#include "esp_check.h"
#include "esp_event.h"
#include "esp_eth.h"
#include "esp_wifi.h"
#include "ethernet_init.h"
#include "esp_log.h"
#include "esp_netif.h"

#include "esp_openthread.h"
#include "esp_openthread_border_router.h"
#include "esp_openthread_lock.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "openthread/trel.h"
#include "idf61_binding.h"

#include "example_common_private.h"
#include "protocol_examples_common.h"

static const char *TAG = "donglem_backbone";
static TaskHandle_t s_task = NULL;

#if CONFIG_EXAMPLE_CONNECT_ETHERNET
static bool s_eth_start_attempted;
static atomic_bool s_eth_start_fault;
static esp_eth_handle_t s_eth_handle;
static esp_netif_t *s_eth_netif;

// Failed startup is terminal for this boot. Retain attached objects: native
// bridge ports and queued events may still reference them. No retry or free of
// partially attached glue/netifs. Stop the MAC and drop any in-flight RX.
static esp_err_t discard_ethernet_rx(esp_eth_handle_t handle, uint8_t *buffer,
                                    uint32_t length, void *priv)
{
    free(buffer);
    return ESP_OK;
}

static void contain_ethernet_event(void *arg, esp_event_base_t base, int32_t event, void *data)
{
    if (!s_eth_start_fault) {
        return;
    }
    if (s_eth_netif) {
        esp_netif_action_disconnected(s_eth_netif, base, event, data);
    }
    donglem_bridge_quiesce();
}

static esp_err_t configure_ethernet_ipv4(esp_netif_t *netif)
{
    donglem_network_config_t config;

    ESP_RETURN_ON_ERROR(
        donglem_network_config_load(&config),
        TAG,
        "Failed to load Ethernet configuration");

    if (config.eth_dhcp) {
        ESP_LOGI(TAG, "Infrastructure IPv4 configuration: DHCP");
        return ESP_OK;
    }

    esp_netif_ip_info_t ip_info = {0};

    if (esp_netif_str_to_ip4(config.eth_ip, &ip_info.ip) != ESP_OK ||
        esp_netif_str_to_ip4(config.eth_netmask, &ip_info.netmask) != ESP_OK ||
        esp_netif_str_to_ip4(config.eth_gateway, &ip_info.gw) != ESP_OK) {
        ESP_LOGE(TAG, "Invalid static Ethernet IPv4 configuration");
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = esp_netif_dhcpc_stop(netif);

    if (err != ESP_OK &&
        err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
        ESP_LOGE(TAG,
                 "Failed to stop infrastructure DHCP client: %s",
                 esp_err_to_name(err));
        return err;
    }

    ESP_RETURN_ON_ERROR(
        esp_netif_set_ip_info(netif, &ip_info),
        TAG,
        "Failed to set static infrastructure IPv4 configuration");

    if (config.eth_dns[0] != '\0') {
        esp_netif_dns_info_t dns = {0};

        if (esp_netif_str_to_ip4(config.eth_dns,
                                 &dns.ip.u_addr.ip4) != ESP_OK) {
            ESP_LOGE(TAG, "Invalid static Ethernet DNS address");
            return ESP_ERR_INVALID_ARG;
        }

        dns.ip.type = ESP_IPADDR_TYPE_V4;

        ESP_RETURN_ON_ERROR(
            esp_netif_set_dns_info(netif,
                                   ESP_NETIF_DNS_MAIN,
                                   &dns),
            TAG,
            "Failed to set infrastructure DNS");
    }

    ESP_LOGI(TAG,
             "Infrastructure IPv4 configuration: static %s/%s gw %s",
             config.eth_ip,
             config.eth_netmask,
             config.eth_gateway);

    return ESP_OK;
}

static esp_netif_t *ethernet_backbone_netif(void)
{
    if (donglem_bridge_is_active()) {
        return donglem_bridge_get_netif();
    }

    return get_example_netif_from_desc(EXAMPLE_NETIF_DESC_ETH);
}

static void link_local(void *arg, esp_event_base_t base, int32_t event, void *data)
{
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_netif_create_ip6_linklocal(arg));
}

// Own the single permanent EMAC. No blocking example_connect or SDK hooks.
static esp_err_t ethernet_start_once(void)
{
    esp_eth_handle_t *handles = NULL;
    uint8_t count = 0;
    ESP_RETURN_ON_ERROR(ethernet_init_all(&handles, &count), TAG, "EMAC init");
    if (count != 1) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(ethernet_deinit_all(handles));
        return ESP_ERR_INVALID_STATE;
    }
    esp_eth_handle_t eth = handles[0];
    s_eth_handle = eth;
    free(handles);
    const bool bridge = donglem_bridge_should_start();
    esp_netif_inherent_config_t cfg = ESP_NETIF_INHERENT_DEFAULT_ETH();
    cfg.if_desc = EXAMPLE_NETIF_DESC_ETH;
    cfg.route_prio = 64;
    if (bridge) {
        cfg.flags = 0;
    }
    esp_netif_config_t config = {.base = &cfg, .stack = ESP_NETIF_NETSTACK_DEFAULT_ETH};
    esp_netif_t *netif = esp_netif_new(&config);
    s_eth_netif = netif;
    ESP_RETURN_ON_FALSE(netif, ESP_ERR_NO_MEM, TAG, "Ethernet netif");
    esp_eth_netif_glue_handle_t glue = esp_eth_new_netif_glue(eth);
    ESP_RETURN_ON_FALSE(glue, ESP_ERR_NO_MEM, TAG, "Ethernet glue");
    ESP_RETURN_ON_ERROR(esp_netif_attach(netif, glue), TAG, "Ethernet attach");
    if (bridge) {
        ESP_RETURN_ON_ERROR(donglem_bridge_prepare(netif, eth), TAG, "Prepare BR0");
        netif = donglem_bridge_get_netif();
        ESP_RETURN_ON_FALSE(netif, ESP_ERR_INVALID_STATE, TAG, "Missing BR0");
    } else {
        ESP_RETURN_ON_ERROR(esp_event_handler_register(ETH_EVENT, ETHERNET_EVENT_CONNECTED,
                                                       link_local, netif), TAG, "Link-local handler");
    }
    ESP_RETURN_ON_ERROR(configure_ethernet_ipv4(netif), TAG, "Infrastructure IPv4");
    // Registered last: force down after any native glue handlers for queued
    // START/CONNECTED events if esp_eth_start subsequently reports failure.
    ESP_RETURN_ON_ERROR(esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID,
                       contain_ethernet_event, NULL), TAG, "Ethernet containment handler");
    return esp_eth_start(eth);
}

esp_err_t donglem_ethernet_start(void)
{
    if (s_eth_start_attempted) {
        return ESP_ERR_INVALID_STATE;
    }
    s_eth_start_attempted = true;
    esp_err_t err = ethernet_start_once();
    if (err != ESP_OK) {
        s_eth_start_fault = true;
        if (s_eth_handle) {
            ESP_ERROR_CHECK_WITHOUT_ABORT(esp_eth_update_input_path(s_eth_handle, discard_ethernet_rx, NULL));
            // start sets the FSM before PHY negotiation; stop may report a
            // non-running timer and return before stopping the MAC. Do both.
            (void)esp_eth_stop(s_eth_handle);
            esp_eth_mac_t *mac = NULL;
            if (esp_eth_get_mac_instance(s_eth_handle, &mac) == ESP_OK && mac) {
                ESP_ERROR_CHECK_WITHOUT_ABORT(mac->stop(mac));
            }
        }
        contain_ethernet_event(NULL, ETH_EVENT, ETHERNET_EVENT_STOP, NULL);
        // A START/CONNECTED event may have raced the failing start call. Do
        // not wait for lost-IP or a STOP event (stop itself may fail early).
        if (s_task) {
            xTaskNotifyGive(s_task);
        }
        ESP_LOGE(TAG, "Ethernet unavailable (%s); retaining partial resources until manual restart", esp_err_to_name(err));
    }
    return err;
}

#endif


static esp_netif_t *s_active = NULL;
static esp_netif_t *s_bound = NULL;
static atomic_bool s_binding_fault;
static bool s_trel_restore_pending = false;

#if CONFIG_EXAMPLE_CONNECT_ETHERNET
static bool s_eth_link_up = false;
#endif

static bool netif_has_ipv4(esp_netif_t *netif)
{
    if (netif == NULL) {
        return false;
    }

    esp_netif_ip_info_t ip = {0};

    return esp_netif_get_ip_info(netif, &ip) == ESP_OK &&
           ip.ip.addr != 0;
}

static esp_netif_t *preferred_backbone(void)
{
#if CONFIG_EXAMPLE_CONNECT_ETHERNET
    esp_netif_t *eth = ethernet_backbone_netif();

    if (!s_eth_start_fault && s_eth_link_up && netif_has_ipv4(eth)) {
        return eth;
    }
#endif

#if CONFIG_EXAMPLE_CONNECT_WIFI
    esp_netif_t *wifi =
        get_example_netif_from_desc(EXAMPLE_NETIF_DESC_STA);

    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK && netif_has_ipv4(wifi)) {
        return wifi;
    }
#endif

    return NULL;
}

const char *donglem_backbone_type_name(
    donglem_backbone_type_t type)
{
    switch (type) {
        case DONGLEM_BACKBONE_ETHERNET:
            return "ethernet";

        case DONGLEM_BACKBONE_WIFI:
            return "wifi";

        case DONGLEM_BACKBONE_NONE:
        default:
            return "none";
    }
}

esp_err_t donglem_backbone_get_status(
    donglem_backbone_status_t *status)
{
    if (status == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    *status = (donglem_backbone_status_t){0};
    status->binding_fault = s_binding_fault;

#if CONFIG_EXAMPLE_CONNECT_ETHERNET
    esp_netif_t *eth = ethernet_backbone_netif();

    status->ethernet_start_fault = s_eth_start_fault;
    status->ethernet_link = !s_eth_start_fault && s_eth_link_up;

    if (eth != NULL) {
        esp_netif_ip_info_t ip_info = {0};

        if (esp_netif_get_ip_info(eth, &ip_info) == ESP_OK &&
            ip_info.ip.addr != 0) {
            status->ethernet_has_ip = true;

            esp_ip4addr_ntoa(&ip_info.ip,
                             status->ethernet_ip,
                             sizeof(status->ethernet_ip));

            esp_ip4addr_ntoa(&ip_info.netmask,
                             status->ethernet_netmask,
                             sizeof(status->ethernet_netmask));

            esp_ip4addr_ntoa(&ip_info.gw,
                             status->ethernet_gateway,
                             sizeof(status->ethernet_gateway));
        }

        esp_netif_dns_info_t dns = {0};

        if (esp_netif_get_dns_info(
                eth,
                ESP_NETIF_DNS_MAIN,
                &dns) == ESP_OK &&
            dns.ip.type == ESP_IPADDR_TYPE_V4 &&
            dns.ip.u_addr.ip4.addr != 0) {
            esp_ip4addr_ntoa(&dns.ip.u_addr.ip4,
                             status->ethernet_dns,
                             sizeof(status->ethernet_dns));
        }
    }

    if (eth != NULL && s_active == eth) {
        status->active = DONGLEM_BACKBONE_ETHERNET;
    }
#endif

#if CONFIG_EXAMPLE_CONNECT_WIFI
    esp_netif_t *wifi =
        get_example_netif_from_desc(EXAMPLE_NETIF_DESC_STA);

    status->wifi_has_ip = netif_has_ipv4(wifi);

    if (wifi != NULL && s_active == wifi) {
        status->active = DONGLEM_BACKBONE_WIFI;
    }
#endif

    return ESP_OK;
}

static const char *backbone_name(esp_netif_t *netif)
{
    if (netif == NULL) {
        return "none";
    }

#if CONFIG_EXAMPLE_CONNECT_ETHERNET
    if (netif == ethernet_backbone_netif()) {
        return donglem_bridge_is_active()
                   ? "Ethernet bridge"
                   : "Ethernet";
    }
#endif

#if CONFIG_EXAMPLE_CONNECT_WIFI
    if (netif ==
        get_example_netif_from_desc(EXAMPLE_NETIF_DESC_STA)) {
        return "Wi-Fi";
    }
#endif

    return "unknown";
}

static void reconcile_backbone(void)
{
    esp_netif_t *preferred = preferred_backbone();

    // Also quiesce TREL on a cold boot with no usable infrastructure.
    if (s_binding_fault || (preferred == s_active && (s_bound || s_trel_restore_pending))) {
        return;
    }
    ESP_LOGI(TAG, "Backbone transition: %s -> %s",
             backbone_name(s_active), backbone_name(preferred));
    if (!esp_openthread_lock_acquire(portMAX_DELAY)) {
        ESP_LOGE(TAG, "Cannot acquire OT lock");
        return;
    }
    otInstance *instance = esp_openthread_get_instance();
    esp_err_t err = ESP_OK;
    if (otTrelIsEnabled(instance)) {
        otTrelSetEnabled(instance, false);
        s_trel_restore_pending = true;
    }

    // Suspend infrastructure only. Leave the DNS workflow resident so
    // pending queries can complete/time out without closing FDs in select.
    s_active = NULL;
    err = suspend_infrastructure(instance);
    if (err != ESP_OK) {
        goto fault;
    }
    if (!preferred) {
        withdraw_backbone_router(instance);
        ESP_LOGI(TAG, "No backbone, local Thread remains enabled");
        esp_openthread_lock_release();
        return;
    }
    err = bind_infrastructure(instance, preferred, s_bound);
    if (err != ESP_OK) {
        goto fault;
    }
    s_bound = preferred;
    otDnssdUpstreamQuerySetEnabled(instance, true);
    s_active = preferred;

    ESP_LOGI(TAG,
             "OpenThread backbone is now %s",
             backbone_name(s_active));

    if (s_trel_restore_pending) {
        ESP_LOGI(TAG,
                 "Restarting TREL on %s",
                 backbone_name(s_active));
        otTrelSetEnabled(instance, true);
        s_trel_restore_pending = false;
    }

    esp_openthread_lock_release();
    return;

fault:
    // The private port has no transactional rollback on partial init.
    // Do not call init twice or destroy a running Thread instance.
    s_active = NULL;
    s_binding_fault = true;
    // Initial init can enable routing/DNS before failing. Apply the same safe
    // state to initial and later failures. No retry, reboot, or full BR deinit.
    ESP_ERROR_CHECK_WITHOUT_ABORT(suspend_infrastructure(instance));
    withdraw_backbone_router(instance);
    ESP_LOGE(TAG, "Backbone binding fault (%s); local Thread retained, manual recovery required", esp_err_to_name(err));
    esp_openthread_lock_release();
}

static void network_event_handler(void *arg,
                                  esp_event_base_t event_base,
                                  int32_t event_id,
                                  void *event_data)
{
    bool relevant = false;

#if CONFIG_EXAMPLE_CONNECT_ETHERNET
    if (event_base == ETH_EVENT) {
        switch (event_id) {
        case ETHERNET_EVENT_CONNECTED:
            s_eth_link_up = true;
            ESP_LOGI(TAG, "Ethernet physical link up");
            relevant = true;
            break;

        case ETHERNET_EVENT_STOP:
        case ETHERNET_EVENT_DISCONNECTED:
            s_eth_link_up = false;
            ESP_LOGW(TAG, "Ethernet physical link down");
            relevant = true;
            break;

        default:
            break;
        }
    }
#endif

#if CONFIG_EXAMPLE_CONNECT_WIFI
    if (event_base == WIFI_EVENT &&
        (event_id == WIFI_EVENT_STA_DISCONNECTED || event_id == WIFI_EVENT_STA_STOP)) {
        relevant = true;
    }
#endif

    if (event_base == IP_EVENT) {
        switch (event_id) {
#if CONFIG_EXAMPLE_CONNECT_ETHERNET
        case IP_EVENT_ETH_GOT_IP:
            relevant = true;
            break;

        case IP_EVENT_ETH_LOST_IP:
            relevant = true;
            break;
#endif

#if CONFIG_EXAMPLE_CONNECT_WIFI
        case IP_EVENT_STA_GOT_IP:
        case IP_EVENT_STA_LOST_IP:
            relevant = true;
            break;
#endif

        default:
            break;
        }
    }

    if (relevant && s_task != NULL) {
        xTaskNotifyGive(s_task);
    }
}

static void backbone_task(void *arg)
{
    /*
     * Initial reconciliation matters if an interface acquired an IP
     * immediately before our task began running.
     */
    reconcile_backbone();

    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        /*
         * Events only tell us that something changed.
         * Always inspect the actual current netif state here.
         */
        reconcile_backbone();
    }
}

esp_err_t donglem_backbone_init(void)
{
    if (s_task != NULL) {
        return ESP_ERR_INVALID_STATE;
    }

#if CONFIG_EXAMPLE_CONNECT_ETHERNET
    esp_err_t err = esp_event_handler_register(
        ETH_EVENT,
        ESP_EVENT_ANY_ID,
        network_event_handler,
        NULL);

    if (err != ESP_OK) {
        return err;
    }
#endif

    err = esp_event_handler_register(
        IP_EVENT,
        ESP_EVENT_ANY_ID,
        network_event_handler,
        NULL);

    if (err != ESP_OK) {
#if CONFIG_EXAMPLE_CONNECT_ETHERNET
        esp_event_handler_unregister(
            ETH_EVENT,
            ESP_EVENT_ANY_ID,
            network_event_handler);
#endif
        return err;
    }

#if CONFIG_EXAMPLE_CONNECT_WIFI
    err = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, network_event_handler, NULL);
    if (err != ESP_OK) {
        esp_event_handler_unregister(IP_EVENT, ESP_EVENT_ANY_ID, network_event_handler);
#if CONFIG_EXAMPLE_CONNECT_ETHERNET
        esp_event_handler_unregister(ETH_EVENT, ESP_EVENT_ANY_ID, network_event_handler);
#endif
        return err;
    }
#endif

    BaseType_t rc = xTaskCreate(backbone_task,
                                "donglem_backbone",
                                6144,
                                NULL,
                                4,
                                &s_task);

    if (rc != pdPASS) {
#if CONFIG_EXAMPLE_CONNECT_WIFI
        esp_event_handler_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, network_event_handler);
#endif
        s_task = NULL;

        esp_event_handler_unregister(
            IP_EVENT,
            ESP_EVENT_ANY_ID,
            network_event_handler);

#if CONFIG_EXAMPLE_CONNECT_ETHERNET
        esp_event_handler_unregister(
            ETH_EVENT,
            ESP_EVENT_ANY_ID,
            network_event_handler);
#endif

        return ESP_ERR_NO_MEM;
    }

    /*
     * Force one reconciliation after both the handler and worker
     * are fully installed. This also covers an IP event that occurred
     * during manager initialisation.
     */
    xTaskNotifyGive(s_task);

    ESP_LOGI(TAG, "Runtime backbone manager initialised");

    return ESP_OK;
}


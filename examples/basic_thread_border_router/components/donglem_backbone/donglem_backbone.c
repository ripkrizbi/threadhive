#include "donglem_backbone.h"

#include <stdbool.h>

#include "esp_event.h"
#include "esp_eth.h"
#include "esp_log.h"
#include "esp_netif.h"

#include "esp_openthread.h"
#include "esp_openthread_border_router.h"
#include "esp_openthread_lock.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "openthread/trel.h"

#include "example_common_private.h"
#include "protocol_examples_common.h"

#if CONFIG_EXAMPLE_CONNECT_WIFI
#include "esp_ot_wifi_cmd.h"
#endif

static const char *TAG = "donglem_backbone";

static TaskHandle_t s_task = NULL;
static esp_netif_t *s_active = NULL;
static bool s_br_initialized = false;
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
    esp_netif_t *eth =
        get_example_netif_from_desc(EXAMPLE_NETIF_DESC_ETH);

    if (s_eth_link_up && netif_has_ipv4(eth)) {
        return eth;
    }
#endif

#if CONFIG_EXAMPLE_CONNECT_WIFI
    esp_netif_t *wifi =
        get_example_netif_from_desc(EXAMPLE_NETIF_DESC_STA);

    if (netif_has_ipv4(wifi)) {
        return wifi;
    }
#endif

    return NULL;
}

static const char *backbone_name(esp_netif_t *netif)
{
    if (netif == NULL) {
        return "none";
    }

#if CONFIG_EXAMPLE_CONNECT_ETHERNET
    if (netif ==
        get_example_netif_from_desc(EXAMPLE_NETIF_DESC_ETH)) {
        return "Ethernet";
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

    if (preferred == s_active && s_br_initialized) {
        return;
    }

    if (preferred == NULL && !s_br_initialized) {
        return;
    }

    ESP_LOGI(TAG,
             "Backbone transition: %s -> %s",
             backbone_name(s_active),
             backbone_name(preferred));

    esp_openthread_lock_acquire(portMAX_DELAY);

    otInstance *instance = esp_openthread_get_instance();

    /*
     * TREL keeps its own selected infrastructure netif.
     *
     * When an already-running border router changes backbone, stop TREL
     * before tearing down the old BR. The ESP-IDF TREL platform cleanup
     * resets its cached netif, allowing the subsequent enable to discover
     * peers on the new backbone.
     */
    if (s_br_initialized && otTrelIsEnabled(instance)) {
        ESP_LOGI(TAG, "Stopping TREL for backbone transition");
        otTrelSetEnabled(instance, false);
        s_trel_restore_pending = true;
    }

    if (s_br_initialized) {
        esp_err_t err = esp_openthread_border_router_deinit();

        if (err != ESP_OK) {
            ESP_LOGE(TAG,
                     "Border router deinit failed: %s",
                     esp_err_to_name(err));

            if (s_trel_restore_pending) {
                ESP_LOGI(TAG, "Restoring TREL after failed BR deinit");
                otTrelSetEnabled(instance, true);
                s_trel_restore_pending = false;
            }

            esp_openthread_lock_release();
            return;
        }

        s_br_initialized = false;
        s_active = NULL;

#if CONFIG_EXAMPLE_CONNECT_WIFI
        esp_ot_wifi_border_router_init_flag_set(false);
#endif
    }

    /*
     * No usable infrastructure interface.
     *
     * Deliberately leave Thread itself running. If TREL was stopped during
     * teardown, leave it stopped until a usable backbone comes back.
     */
    if (preferred == NULL) {
        ESP_LOGW(TAG,
                 "No usable backbone; Thread remains active locally");
        esp_openthread_lock_release();
        return;
    }

    /*
     * ESP-IDF 5.5.4 implementation note:
     *
     * The public API documents set_backbone_netif() as pre-OT-init.
     * In this IDF version the function only replaces the stored netif
     * pointer, while BR deinit tears down the old infra interface.
     *
     * We therefore switch only between a complete BR deinit/init pair.
     */
    esp_openthread_set_backbone_netif(preferred);

    esp_err_t err = esp_openthread_border_router_init();

    if (err != ESP_OK) {
        ESP_LOGE(TAG,
                 "Border router init on %s failed: %s",
                 backbone_name(preferred),
                 esp_err_to_name(err));

        esp_openthread_lock_release();
        return;
    }

    s_active = preferred;
    s_br_initialized = true;

#if CONFIG_EXAMPLE_CONNECT_WIFI
    esp_ot_wifi_border_router_init_flag_set(true);
#endif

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

    if (event_base == IP_EVENT) {
        switch (event_id) {
#if CONFIG_EXAMPLE_CONNECT_ETHERNET
        case IP_EVENT_ETH_GOT_IP:
            /*
             * Link-up can occur before this manager registers its
             * ETH_EVENT handler during boot. A valid Ethernet IPv4
             * therefore also proves that the physical link is up.
             */
            s_eth_link_up = true;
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

    BaseType_t rc = xTaskCreate(backbone_task,
                                "donglem_backbone",
                                6144,
                                NULL,
                                4,
                                &s_task);

    if (rc != pdPASS) {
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


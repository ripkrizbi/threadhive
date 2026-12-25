/*
 * SPDX-FileCopyrightText: 2021-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 *
 */

#include "border_router_launch.h"

#include "esp_br_dataset.h"
#include <stdio.h>
#include <string.h>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_openthread.h"
#include "esp_openthread_border_router.h"
#include "esp_openthread_lock.h"
#include "esp_openthread_netif_glue.h"
#include "esp_openthread_types.h"
#include "esp_ot_cli_extension.h"
#include "esp_ot_rcp_update.h"
#include "esp_rcp_update.h"
#include "esp_vfs_eventfd.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#if CONFIG_OPENTHREAD_BR_SOFTAP_SETUP
#include "esp_br_wifi_config.h"
#endif
#include "openthread/backbone_router_ftd.h"
#include "openthread/border_router.h"
#include "openthread/cli.h"
#include "openthread/dataset_ftd.h"
#include "openthread/error.h"
#include "openthread/instance.h"
#include "openthread/ip6.h"
#include "openthread/logging.h"
#include "openthread/platform/radio.h"
#include "openthread/tasklet.h"
#include "openthread/thread_ftd.h"

#if CONFIG_OPENTHREAD_CLI_WIFI
#include "esp_ot_wifi_cmd.h"
#endif

#if CONFIG_OPENTHREAD_BR_AUTO_START
#include "esp_wifi.h"
#include "example_common_private.h"
#include "protocol_examples_common.h"
#endif
#include "ot_examples_common.h"
#include "donglem_backbone.h"
#include "donglem_wifi.h"
#include "donglem_bridge.h"


void tcp_cli_start(void);

#if !CONFIG_EXAMPLE_CONNECT_WIFI && !CONFIG_EXAMPLE_CONNECT_ETHERNET
#error No backbone netif!
#endif

#define TAG "esp_ot_br"

#if CONFIG_OPENTHREAD_BR_AUTO_START
// Called with the OT lock held. Keep infrastructure available for recovery.
static void start_thread_from_settings(void)
{
    if (esp_br_dataset_recover(esp_openthread_get_instance()) != OT_ERROR_NONE) {
        ESP_LOGE(TAG, "Interrupted dataset change not recovered; Thread startup deferred");
        return;
    }

    otOperationalDatasetTlvs dataset;
    otError error =
        esp_br_read_active_dataset(esp_openthread_get_instance(), &dataset);

    if (error != OT_ERROR_NONE && error != OT_ERROR_NOT_FOUND) {
        ESP_LOGE(TAG, "Active dataset read failed (%d); Thread startup deferred", error);
        return;
    }
    if (error == OT_ERROR_NONE) {
        if (!esp_br_dataset_has_network_key(&dataset)) {
            ESP_LOGE(TAG, "Active dataset has no Network Key; Thread startup deferred");
            return;
        }
        // Instance initialization already applied this dataset. Saving it again
        // would destroy and re-import its keys on every boot, and a power loss in
        // between would lose them.
        otInstance *instance = esp_openthread_get_instance();
        if (otIp6SetEnabled(instance, true) != OT_ERROR_NONE ||
            otThreadSetEnabled(instance, true) != OT_ERROR_NONE) {
            ESP_LOGE(TAG, "Thread auto-start failed");
        }
        return;
    }

    {
        otOperationalDataset new_dataset;

        error = otDatasetCreateNewNetwork(
            esp_openthread_get_instance(),
            &new_dataset);

        if (error != OT_ERROR_NONE) {
            ESP_LOGE(TAG, "Dataset creation failed (%d)", error);
            return;
        }

        uint8_t mac[6];

        if (esp_read_mac(mac, ESP_MAC_BASE) == ESP_OK) {
            char network_name[OT_NETWORK_NAME_MAX_SIZE + 1];

            snprintf(network_name,
                     sizeof(network_name),
                     "ESP-BR-%02X%02X",
                     mac[4],
                     mac[5]);

            memcpy(new_dataset.mNetworkName.m8,
                   network_name,
                   strlen(network_name) + 1);

            new_dataset.mComponents.mIsNetworkNamePresent = true;
        }

        otDatasetConvertToTlvs(&new_dataset, &dataset);

        ESP_LOGI(TAG, "Created new random Thread dataset");
    }

    if (esp_openthread_auto_start(&dataset) != ESP_OK) {
        ESP_LOGE(TAG, "Thread auto-start failed");
    }
}

static void ot_br_init(void *ctx)
{
    ESP_ERROR_CHECK(donglem_bridge_configure());

    /*
     * Start Thread independently of infrastructure availability.
     * donglem_backbone will manage border-routing
     * services whenever a usable backbone appears.
     */
    esp_openthread_lock_acquire(portMAX_DELAY);

    start_thread_from_settings();
    esp_openthread_lock_release();

    ESP_ERROR_CHECK(donglem_backbone_init());

#if CONFIG_EXAMPLE_CONNECT_ETHERNET
    ESP_LOGI(TAG, "Starting Ethernet non-blocking");
    ESP_ERROR_CHECK_WITHOUT_ABORT(donglem_ethernet_start());

    /*
     * In AP bridge mode, donglem_bridge_prepare() was called from the
     * application Ethernet initializer. Ethernet is now running, so start the
     * already-configured bridged AP.
     */
    if (donglem_bridge_is_active()) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(donglem_bridge_start_wifi());
    }
#endif

#if CONFIG_EXAMPLE_CONNECT_WIFI
    char wifi_ssid[32] = "";
    char wifi_password[64] = "";
    bool has_nvs_wifi_config = false;

    /*
     * AP-only bridge mode owns Wi-Fi initialization itself.
     * STA and STA_AP continue to use the existing Wi-Fi path.
     */
    if (!donglem_bridge_should_start()) {
        example_wifi_start();
        ESP_ERROR_CHECK(donglem_wifi_start_ap());
    }

    if (esp_ot_wifi_config_get_ssid(wifi_ssid) == ESP_OK) {
        esp_ot_wifi_config_get_password(wifi_password);
        has_nvs_wifi_config = true;
    }

    wifi_config_t wifi_config = {
        .sta = {
            .scan_method = EXAMPLE_WIFI_SCAN_METHOD,
            .sort_method = EXAMPLE_WIFI_CONNECT_AP_SORT_METHOD,
            .threshold.rssi = CONFIG_EXAMPLE_WIFI_SCAN_RSSI_THRESHOLD,
            .threshold.authmode = EXAMPLE_WIFI_SCAN_AUTH_MODE_THRESHOLD,
        },
    };

    bool start_wifi_sta = false;

    if (!donglem_wifi_sta_enabled()) {
        ESP_LOGI(TAG, "Wi-Fi STA disabled by infrastructure configuration");
    } else if (has_nvs_wifi_config && wifi_ssid[0] != '\0') {
        strncpy((char *)wifi_config.sta.ssid,
                wifi_ssid,
                sizeof(wifi_config.sta.ssid) - 1);

        strncpy((char *)wifi_config.sta.password,
                wifi_password,
                sizeof(wifi_config.sta.password) - 1);

        ESP_LOGI(TAG, "Starting Wi-Fi using stored configuration");
        start_wifi_sta = true;
    } else {
        ESP_LOGI(TAG, "No Wi-Fi STA configuration; STA connection skipped");
    }

    if (start_wifi_sta) {
        ESP_ERROR_CHECK(example_wifi_sta_do_connect(wifi_config, false));
    }
#endif

    vTaskDelete(NULL);
}
#endif // CONFIG_OPENTHREAD_BR_AUTO_START


void launch_openthread_border_router(const esp_openthread_config_t *config,
                                     const esp_rcp_update_config_t *update_config)
{
#if CONFIG_OPENTHREAD_CLI
    ot_console_start();
#endif

#if CONFIG_ESP_COEX_EXTERNAL_COEXIST_ENABLE
    ot_external_coexist_init();
#endif

#if CONFIG_AUTO_UPDATE_RCP
    ESP_ERROR_CHECK(esp_rcp_update_init(update_config));
    esp_ot_register_rcp_handler();
#else
    OT_UNUSED_VARIABLE(update_config);
#endif

#if CONFIG_OPENTHREAD_BR_AUTO_START
    // Creating the instance reads the dataset, which can assert on a half-saved one.
    esp_br_dataset_prepare_recovery();
#endif
    ESP_ERROR_CHECK(esp_openthread_start(config));

#if CONFIG_OPENTHREAD_CLI_WIFI && CONFIG_OPENTHREAD_BR_AUTO_START
    // Reserve BR ownership before exposing the Wi-Fi command. Its default
    // success path otherwise initializes a second BR outside the manager.
    esp_ot_wifi_border_router_init_flag_set(true);
#endif
    tcp_cli_start();

#if CONFIG_AUTO_UPDATE_RCP
    esp_ot_update_rcp_if_different();
#endif
#if CONFIG_OPENTHREAD_CLI_ESP_EXTENSION
    esp_cli_custom_command_init();
#endif
    ot_register_external_commands();
#if CONFIG_OPENTHREAD_BR_AUTO_START
    xTaskCreate(ot_br_init, "ot_br_init", 6144, NULL, 4, NULL);
#endif
}

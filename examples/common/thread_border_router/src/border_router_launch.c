/*
 * SPDX-FileCopyrightText: 2021-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 *
 */

#include "border_router_launch.h"

#include <assert.h>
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


void tcp_cli_start(void);

#if !CONFIG_EXAMPLE_CONNECT_WIFI && !CONFIG_EXAMPLE_CONNECT_ETHERNET
#error No backbone netif!
#endif

#define TAG "esp_ot_br"

#if CONFIG_EXAMPLE_CONNECT_WIFI && CONFIG_OPENTHREAD_BR_AUTO_START
/**
 * @brief Save Wi-Fi configuration to NVS and connect
 *
 * @param ssid Wi-Fi SSID
 * @param password Wi-Fi password (can be NULL for open network)
 * @return true if connection successful, false otherwise
 */
static bool wifi_config_save_and_connect(const char *ssid, const char *password)
{
    if (esp_ot_wifi_connect(ssid, password) == ESP_OK) {
        ESP_LOGI(TAG, "Connected to Wi-Fi: %s", ssid);

        // Save to NVS
        if (esp_ot_wifi_config_set_ssid(ssid) != ESP_OK) {
            ESP_LOGE(TAG, "Failed to save Wi-Fi SSID to NVS");
            return false;
        }

        if (password && strlen(password) > 0) {
            if (esp_ot_wifi_config_set_password(password) != ESP_OK) {
                ESP_LOGE(TAG, "Failed to save Wi-Fi password to NVS");
                return false;
            }
        } else {
            // Clear password for open network
            if (esp_ot_wifi_config_set_password("") != ESP_OK) {
                ESP_LOGE(TAG, "Failed to clear Wi-Fi password in NVS");
                return false;
            }
        }
        return true;
    }
    return false;
}
#endif


#if CONFIG_OPENTHREAD_BR_AUTO_START
static void ot_br_init(void *ctx)
{
#if CONFIG_EXAMPLE_CONNECT_ETHERNET
    ESP_LOGI(TAG, "Starting Ethernet non-blocking");
    example_ethernet_start();
#endif

#if CONFIG_EXAMPLE_CONNECT_WIFI
    char wifi_ssid[32] = "";
    char wifi_password[64] = "";
    bool has_nvs_wifi_config = false;

    example_wifi_start();

    ESP_ERROR_CHECK(donglem_wifi_start_ap());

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

        ESP_LOGI(TAG,
                 "Starting Wi-Fi non-blocking using stored SSID: %s",
                 wifi_ssid);

        start_wifi_sta = true;
    } else if (CONFIG_EXAMPLE_WIFI_SSID[0] != '\0') {
        strncpy((char *)wifi_config.sta.ssid,
                CONFIG_EXAMPLE_WIFI_SSID,
                sizeof(wifi_config.sta.ssid) - 1);

        strncpy((char *)wifi_config.sta.password,
                CONFIG_EXAMPLE_WIFI_PASSWORD,
                sizeof(wifi_config.sta.password) - 1);

        ESP_LOGI(TAG,
                 "Starting Wi-Fi non-blocking using configured SSID: %s",
                 CONFIG_EXAMPLE_WIFI_SSID);

        start_wifi_sta = true;
    } else {
        ESP_LOGI(TAG, "No Wi-Fi STA configuration; STA connection skipped");
    }

    if (start_wifi_sta) {
        ESP_ERROR_CHECK(example_wifi_sta_do_connect(wifi_config, false));
    }
#endif

    /*
     * Start Thread independently of infrastructure availability.
     * donglem_backbone will initialise/deinitialise border-routing
     * services whenever a usable backbone appears.
     */
    esp_openthread_lock_acquire(portMAX_DELAY);

    otOperationalDatasetTlvs dataset;
    otError error =
        otDatasetGetActiveTlvs(esp_openthread_get_instance(), &dataset);

    if (error != OT_ERROR_NONE) {
        otOperationalDataset new_dataset;

        error = otDatasetCreateNewNetwork(
            esp_openthread_get_instance(),
            &new_dataset);

        assert(error == OT_ERROR_NONE);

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

    ESP_ERROR_CHECK(esp_openthread_auto_start(&dataset));

    esp_openthread_lock_release();

    ESP_ERROR_CHECK(donglem_backbone_init());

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

    ESP_ERROR_CHECK(esp_openthread_start(config));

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

#include "donglem_wifi.h"

#include <string.h>

#include "donglem_network_config.h"

#include "esp_check.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"

static const char *TAG = "donglem_wifi";

static esp_netif_t *s_ap_netif = NULL;

esp_err_t donglem_wifi_start_ap(void)
{
    donglem_network_config_t config;

    ESP_RETURN_ON_ERROR(
        donglem_network_config_load(&config),
        TAG,
        "Failed to load Wi-Fi configuration");

    if (config.wifi_mode != DONGLEM_WIFI_MODE_AP &&
        config.wifi_mode != DONGLEM_WIFI_MODE_STA_AP) {
        ESP_LOGI(TAG, "SoftAP disabled by configuration");
        return ESP_OK;
    }

    if (config.ap_ssid[0] == '\0') {
        ESP_LOGW(TAG, "SoftAP requested but SSID is empty");
        return ESP_OK;
    }

    if (s_ap_netif != NULL) {
        ESP_LOGW(TAG, "SoftAP already initialized");
        return ESP_OK;
    }

    /*
     * Wi-Fi itself is initialized and started by example_wifi_start().
     * Add the AP netif and default AP handlers to that existing driver.
     */
    s_ap_netif = esp_netif_create_default_wifi_ap();
    if (s_ap_netif == NULL) {
        ESP_LOGE(TAG, "Failed to create SoftAP netif");
        return ESP_FAIL;
    }

    wifi_config_t ap_config = {0};

    strlcpy((char *)ap_config.ap.ssid,
            config.ap_ssid,
            sizeof(ap_config.ap.ssid));

    strlcpy((char *)ap_config.ap.password,
            config.ap_password,
            sizeof(ap_config.ap.password));

    ap_config.ap.ssid_len = strlen(config.ap_ssid);
    ap_config.ap.channel = config.ap_channel;
    ap_config.ap.ssid_hidden = config.ap_hidden;
    ap_config.ap.max_connection = config.ap_max_clients;

    if (config.ap_password[0] == '\0') {
        ap_config.ap.authmode = WIFI_AUTH_OPEN;
    } else {
        if (strlen(config.ap_password) < 8) {
            ESP_LOGE(TAG,
                     "SoftAP password must be at least 8 characters");
            return ESP_ERR_INVALID_ARG;
        }

        ap_config.ap.authmode = WIFI_AUTH_WPA2_PSK;
    }

    wifi_mode_t wifi_mode =
        (config.wifi_mode == DONGLEM_WIFI_MODE_STA_AP)
            ? WIFI_MODE_APSTA
            : WIFI_MODE_AP;

    ESP_RETURN_ON_ERROR(
        esp_wifi_set_mode(wifi_mode),
        TAG,
        "Failed to enable SoftAP mode");

    ESP_RETURN_ON_ERROR(
        esp_wifi_set_config(WIFI_IF_AP, &ap_config),
        TAG,
        "Failed to configure SoftAP");

    ESP_LOGI(TAG,
             "SoftAP enabled: SSID=\"%s\", channel=%u, max clients=%u",
             config.ap_ssid,
             config.ap_channel,
             config.ap_max_clients);

    return ESP_OK;
}

bool donglem_wifi_sta_enabled(void)
{
    donglem_network_config_t config;

    if (donglem_network_config_load(&config) != ESP_OK) {
        return false;
    }

    return config.wifi_mode == DONGLEM_WIFI_MODE_STA ||
           config.wifi_mode == DONGLEM_WIFI_MODE_STA_AP;
}

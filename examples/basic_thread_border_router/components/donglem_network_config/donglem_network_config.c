#include "donglem_network_config.h"

#include <string.h>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "nvs.h"

#define NVS_NAMESPACE "donglem_net"

static const char *TAG = "donglem_net_cfg";

static nvs_handle_t s_nvs = 0;

static void set_defaults(donglem_network_config_t *config)
{
    memset(config, 0, sizeof(*config));

    /*
     * STA is the normal optional failover interface. On a fresh device with
     * no stored STA credentials, startup simply skips the connection attempt.
     */
    config->wifi_mode = DONGLEM_WIFI_MODE_STA;

    /*
     * Empty hostname means "derive donglem-otbr-XXXX from the base MAC".
     */
    config->hostname[0] = '\0';

    config->ap_channel = 1;
    config->ap_hidden = false;
    config->ap_isolation = false;
    config->ap_max_clients = 4;

    /*
     * Ethernet is DHCP by default.
     */
    config->eth_dhcp = true;
}

static esp_err_t get_string(const char *key, char *value, size_t size)
{
    size_t length = size;
    esp_err_t err = nvs_get_str(s_nvs, key, value, &length);

    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }

    return err;
}

esp_err_t donglem_network_config_init(void)
{
    if (s_nvs != 0) {
        return ESP_OK;
    }

    return nvs_open(NVS_NAMESPACE, NVS_READWRITE, &s_nvs);
}

esp_err_t donglem_network_config_load(donglem_network_config_t *config)
{
    ESP_RETURN_ON_FALSE(config != NULL,
                        ESP_ERR_INVALID_ARG,
                        TAG,
                        "config is NULL");

    ESP_RETURN_ON_FALSE(s_nvs != 0,
                        ESP_ERR_INVALID_STATE,
                        TAG,
                        "NVS not initialized");

    set_defaults(config);

    uint8_t value = 0;

    if (nvs_get_u8(s_nvs, "wifi_mode", &value) == ESP_OK) {
        if (value <= DONGLEM_WIFI_MODE_STA_AP) {
            config->wifi_mode = (donglem_wifi_mode_t)value;
        }
    }

    ESP_RETURN_ON_ERROR(
        get_string("hostname", config->hostname, sizeof(config->hostname)),
        TAG,
        "Failed reading hostname");

    ESP_RETURN_ON_ERROR(
        get_string("ap_ssid", config->ap_ssid, sizeof(config->ap_ssid)),
        TAG,
        "Failed reading AP SSID");

    ESP_RETURN_ON_ERROR(
        get_string("ap_pass", config->ap_password, sizeof(config->ap_password)),
        TAG,
        "Failed reading AP password");

    if (nvs_get_u8(s_nvs, "ap_channel", &value) == ESP_OK) {
        config->ap_channel = value;
    }

    if (nvs_get_u8(s_nvs, "ap_hidden", &value) == ESP_OK) {
        config->ap_hidden = value != 0;
    }

    if (nvs_get_u8(s_nvs, "ap_isolate", &value) == ESP_OK) {
        config->ap_isolation = value != 0;
    }

    if (nvs_get_u8(s_nvs, "ap_max", &value) == ESP_OK) {
        config->ap_max_clients = value;
    }

    if (nvs_get_u8(s_nvs, "eth_dhcp", &value) == ESP_OK) {
        config->eth_dhcp = value != 0;
    }

    ESP_RETURN_ON_ERROR(
        get_string("eth_ip", config->eth_ip, sizeof(config->eth_ip)),
        TAG,
        "Failed reading Ethernet IP");

    ESP_RETURN_ON_ERROR(
        get_string("eth_mask", config->eth_netmask, sizeof(config->eth_netmask)),
        TAG,
        "Failed reading Ethernet netmask");

    ESP_RETURN_ON_ERROR(
        get_string("eth_gw", config->eth_gateway, sizeof(config->eth_gateway)),
        TAG,
        "Failed reading Ethernet gateway");

    ESP_RETURN_ON_ERROR(
        get_string("eth_dns", config->eth_dns, sizeof(config->eth_dns)),
        TAG,
        "Failed reading Ethernet DNS");

    return ESP_OK;
}

esp_err_t donglem_network_config_save(const donglem_network_config_t *config)
{
    ESP_RETURN_ON_FALSE(config != NULL,
                        ESP_ERR_INVALID_ARG,
                        TAG,
                        "config is NULL");

    ESP_RETURN_ON_FALSE(s_nvs != 0,
                        ESP_ERR_INVALID_STATE,
                        TAG,
                        "NVS not initialized");

    ESP_RETURN_ON_ERROR(nvs_set_str(s_nvs, "hostname", config->hostname),
                        TAG, "Failed writing hostname");

    ESP_RETURN_ON_ERROR(nvs_set_u8(s_nvs, "wifi_mode", config->wifi_mode),
                        TAG, "Failed writing Wi-Fi mode");

    ESP_RETURN_ON_ERROR(nvs_set_str(s_nvs, "ap_ssid", config->ap_ssid),
                        TAG, "Failed writing AP SSID");

    ESP_RETURN_ON_ERROR(nvs_set_str(s_nvs, "ap_pass", config->ap_password),
                        TAG, "Failed writing AP password");

    ESP_RETURN_ON_ERROR(nvs_set_u8(s_nvs, "ap_channel", config->ap_channel),
                        TAG, "Failed writing AP channel");

    ESP_RETURN_ON_ERROR(nvs_set_u8(s_nvs, "ap_hidden", config->ap_hidden),
                        TAG, "Failed writing AP hidden state");

    ESP_RETURN_ON_ERROR(nvs_set_u8(s_nvs, "ap_isolate", config->ap_isolation),
                        TAG, "Failed writing AP isolation");

    ESP_RETURN_ON_ERROR(nvs_set_u8(s_nvs, "ap_max", config->ap_max_clients),
                        TAG, "Failed writing AP max clients");

    ESP_RETURN_ON_ERROR(nvs_set_u8(s_nvs, "eth_dhcp", config->eth_dhcp),
                        TAG, "Failed writing Ethernet DHCP state");

    ESP_RETURN_ON_ERROR(nvs_set_str(s_nvs, "eth_ip", config->eth_ip),
                        TAG, "Failed writing Ethernet IP");

    ESP_RETURN_ON_ERROR(nvs_set_str(s_nvs, "eth_mask", config->eth_netmask),
                        TAG, "Failed writing Ethernet netmask");

    ESP_RETURN_ON_ERROR(nvs_set_str(s_nvs, "eth_gw", config->eth_gateway),
                        TAG, "Failed writing Ethernet gateway");

    ESP_RETURN_ON_ERROR(nvs_set_str(s_nvs, "eth_dns", config->eth_dns),
                        TAG, "Failed writing Ethernet DNS");

    ESP_RETURN_ON_ERROR(nvs_commit(s_nvs),
                        TAG,
                        "Failed committing network configuration");

    return ESP_OK;
}

esp_err_t donglem_network_config_reset(void)
{
    ESP_RETURN_ON_FALSE(s_nvs != 0,
                        ESP_ERR_INVALID_STATE,
                        TAG,
                        "NVS not initialized");

    ESP_RETURN_ON_ERROR(nvs_erase_all(s_nvs),
                        TAG,
                        "Failed erasing network configuration");

    ESP_RETURN_ON_ERROR(nvs_commit(s_nvs),
                        TAG,
                        "Failed committing network configuration reset");

    return ESP_OK;
}


esp_err_t donglem_network_config_get_effective_hostname(
    char *hostname,
    size_t hostname_len)
{
    if (hostname == NULL || hostname_len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    donglem_network_config_t config;
    esp_err_t err = donglem_network_config_load(&config);
    if (err != ESP_OK) {
        return err;
    }

    if (config.hostname[0] != '\0') {
        strlcpy(hostname, config.hostname, hostname_len);
        return ESP_OK;
    }

    uint8_t mac[6];
    err = esp_read_mac(mac, ESP_MAC_BASE);
    if (err != ESP_OK) {
        return err;
    }

    snprintf(hostname, hostname_len,
             "donglem-otbr-%02x%02x",
             mac[4], mac[5]);

    return ESP_OK;
}

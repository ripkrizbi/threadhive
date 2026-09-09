#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DONGLEM_HOSTNAME_MAX_LEN       32
#define DONGLEM_AP_SSID_MAX_LEN        33
#define DONGLEM_AP_PASSWORD_MAX_LEN    65
#define DONGLEM_IPV4_STRING_MAX_LEN    16

typedef enum {
    DONGLEM_WIFI_MODE_OFF = 0,
    DONGLEM_WIFI_MODE_STA,
    DONGLEM_WIFI_MODE_AP,
    DONGLEM_WIFI_MODE_STA_AP,
} donglem_wifi_mode_t;

typedef struct {
    char hostname[DONGLEM_HOSTNAME_MAX_LEN];

    donglem_wifi_mode_t wifi_mode;

    char ap_ssid[DONGLEM_AP_SSID_MAX_LEN];
    char ap_password[DONGLEM_AP_PASSWORD_MAX_LEN];
    uint8_t ap_channel;
    bool ap_hidden;
    bool ap_isolation;
    uint8_t ap_max_clients;

    bool eth_dhcp;
    char eth_ip[DONGLEM_IPV4_STRING_MAX_LEN];
    char eth_netmask[DONGLEM_IPV4_STRING_MAX_LEN];
    char eth_gateway[DONGLEM_IPV4_STRING_MAX_LEN];
    char eth_dns[DONGLEM_IPV4_STRING_MAX_LEN];
} donglem_network_config_t;

esp_err_t donglem_network_config_init(void);

esp_err_t donglem_network_config_load(donglem_network_config_t *config);

esp_err_t donglem_network_config_save(const donglem_network_config_t *config);

esp_err_t donglem_network_config_reset(void);

esp_err_t donglem_network_config_get_effective_hostname(
    char *hostname,
    size_t hostname_len);

#ifdef __cplusplus
}
#endif

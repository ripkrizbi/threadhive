#include "donglem_bridge.h"

#include <string.h>

#include "donglem_network_config.h"

#include "esp_check.h"
#include "esp_eth.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_br_glue.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "mdns.h"

#include "protocol_examples_common.h"

static const char *TAG = "donglem_bridge";

static esp_netif_t *s_br_netif = NULL;
static esp_netif_t *s_ap_netif = NULL;
static esp_netif_br_glue_handle_t s_br_glue = NULL;
static bool s_wifi_initialized = false;
static bool s_wifi_started = false;

static bool s_configured;
static bool s_ready;
static bool s_ipv6_started;

esp_err_t donglem_bridge_configure(void)
{
    donglem_network_config_t config;
    ESP_RETURN_ON_ERROR(donglem_network_config_load(&config), TAG,
                        "Failed to load boot bridge mode");
    s_configured = config.wifi_mode == DONGLEM_WIFI_MODE_AP;
    return ESP_OK;
}

bool donglem_bridge_should_start(void)
{
    return s_configured;
}

bool donglem_bridge_is_active(void)
{
    return s_ready;
}

/* Registered after native glue: BR0 has already processed port transitions. */
static void bridge_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (!s_ready) {
        return;
    }
    if (base == IP_EVENT) {
        if (id == IP_EVENT_ETH_GOT_IP) {
            ip_event_got_ip_t *event = data;
            if (event->esp_netif == s_br_netif) {
                ESP_ERROR_CHECK(mdns_netif_action(s_br_netif,
                    MDNS_EVENT_ENABLE_IP4 | MDNS_EVENT_ANNOUNCE_IP4));
            }
        } else if (id == IP_EVENT_ETH_LOST_IP) {
            ip_event_got_ip_t *event = data;
            if (event->esp_netif == s_br_netif) {
                ESP_ERROR_CHECK(mdns_netif_action(s_br_netif, MDNS_EVENT_DISABLE_IP4));
            }
        } else if (id == IP_EVENT_GOT_IP6) {
            ip_event_got_ip6_t *event = data;
            if (event->esp_netif == s_br_netif) {
                ESP_ERROR_CHECK(mdns_netif_action(s_br_netif,
                    MDNS_EVENT_ENABLE_IP6 | MDNS_EVENT_ANNOUNCE_IP6));
            }
        }
        return;
    }
    bool up = esp_netif_is_netif_up(s_br_netif);
    if (up && !s_ipv6_started) {
        ESP_ERROR_CHECK(esp_netif_create_ip6_linklocal(s_br_netif));
        s_ipv6_started = true;
    } else if (!up && s_ipv6_started) {
        s_ipv6_started = false;
        ESP_ERROR_CHECK(mdns_netif_action(s_br_netif,
            MDNS_EVENT_DISABLE_IP4 | MDNS_EVENT_DISABLE_IP6));
    }
}

static esp_err_t configure_ap(
    const donglem_network_config_t *config)
{
    wifi_init_config_t wifi_init = WIFI_INIT_CONFIG_DEFAULT();

    ESP_RETURN_ON_ERROR(
        esp_wifi_init(&wifi_init),
        TAG,
        "Failed to initialize Wi-Fi");

    s_wifi_initialized = true;

    ESP_RETURN_ON_ERROR(
        esp_wifi_set_storage(WIFI_STORAGE_RAM),
        TAG,
        "Failed to set Wi-Fi storage");

    wifi_config_t ap_config = {0};

    strlcpy((char *)ap_config.ap.ssid,
            config->ap_ssid,
            sizeof(ap_config.ap.ssid));

    strlcpy((char *)ap_config.ap.password,
            config->ap_password,
            sizeof(ap_config.ap.password));

    ap_config.ap.ssid_len = strlen(config->ap_ssid);
    ap_config.ap.channel = config->ap_channel;
    ap_config.ap.ssid_hidden = config->ap_hidden;
    ap_config.ap.max_connection = config->ap_max_clients;

    if (config->ap_password[0] == '\0') {
        ap_config.ap.authmode = WIFI_AUTH_OPEN;
    } else {
        if (strlen(config->ap_password) < 8) {
            ESP_LOGE(TAG,
                     "SoftAP password must be at least 8 characters");
            return ESP_ERR_INVALID_ARG;
        }

        ap_config.ap.authmode = WIFI_AUTH_WPA2_PSK;
    }

    ESP_RETURN_ON_ERROR(
        esp_wifi_set_mode(WIFI_MODE_AP),
        TAG,
        "Failed to set AP mode");

    ESP_RETURN_ON_ERROR(
        esp_wifi_set_config(WIFI_IF_AP, &ap_config),
        TAG,
        "Failed to configure AP");

    return ESP_OK;
}

esp_err_t donglem_bridge_prepare(esp_netif_t *eth_netif, esp_eth_handle_t eth_handle)
{
    if (!donglem_bridge_should_start()) {
        return ESP_ERR_INVALID_STATE;
    }

    if (eth_netif == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (s_br_netif != NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    donglem_network_config_t config;

    ESP_RETURN_ON_ERROR(
        donglem_network_config_load(&config),
        TAG,
        "Failed to load bridge configuration");

    if (config.ap_ssid[0] == '\0') {
        ESP_LOGE(TAG, "Cannot bridge SoftAP with empty SSID");
        return ESP_ERR_INVALID_ARG;
    }

    /*
     * Initialize/configure the Wi-Fi driver, but do not start it yet.
     * Ethernet will be started by donglem_ethernet_start() after this
     * function returns.
     */
    ESP_RETURN_ON_ERROR(
        configure_ap(&config),
        TAG,
        "Failed to configure bridged SoftAP");

    /*
     * Create the physical AP interface without an IPv4 address or DHCP
     * server. It exists purely as an IEEE 802.1D bridge port.
     */
    esp_netif_inherent_config_t ap_inherent =
        ESP_NETIF_INHERENT_DEFAULT_WIFI_AP();

    ap_inherent.flags = ESP_NETIF_FLAG_AUTOUP;
    ap_inherent.ip_info = NULL;

    s_ap_netif =
        esp_netif_create_wifi(WIFI_IF_AP, &ap_inherent);

    if (s_ap_netif == NULL) {
        ESP_LOGE(TAG, "Failed to create bridge AP port");
        return ESP_FAIL;
    }

    ESP_RETURN_ON_ERROR(
        esp_wifi_set_default_wifi_ap_handlers(),
        TAG,
        "Failed to install Wi-Fi AP handlers");

    /*
     * BR0 is the only L3 interface on the Ethernet/AP side.
     */
    esp_netif_inherent_config_t br_inherent =
        ESP_NETIF_INHERENT_DEFAULT_BR();

    bridgeif_config_t bridge_config = {
        .max_fdb_dyn_entries = 10,
        .max_fdb_sta_entries = 2,
        .max_ports = 2,
    };

    br_inherent.bridge_info = &bridge_config;

    /*
     * Present the same MAC on BR0 as the physical Ethernet interface.
     */
    if (eth_handle == NULL) {
        ESP_LOGE(TAG, "Ethernet driver handle is unavailable");
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t eth_mac[ETH_ADDR_LEN] = {0};

    ESP_RETURN_ON_ERROR(
        esp_eth_ioctl(eth_handle,
                      ETH_CMD_G_MAC_ADDR,
                      eth_mac),
        TAG,
        "Failed to obtain Ethernet MAC");

    memcpy(br_inherent.mac, eth_mac, ETH_ADDR_LEN);

    esp_netif_config_t br_config = {
        .base = &br_inherent,
        .stack = ESP_NETIF_NETSTACK_DEFAULT_BR,
    };

    s_br_netif = esp_netif_new(&br_config);

    if (s_br_netif == NULL) {
        ESP_LOGE(TAG, "Failed to create BR0");
        return ESP_ERR_NO_MEM;
    }

    s_br_glue = esp_netif_br_glue_new();

    if (s_br_glue == NULL) {
        ESP_LOGE(TAG, "Failed to create bridge glue");
        return ESP_ERR_NO_MEM;
    }

    ESP_RETURN_ON_ERROR(
        esp_netif_br_glue_add_port(s_br_glue, eth_netif),
        TAG,
        "Failed to add Ethernet to bridge");

    ESP_RETURN_ON_ERROR(
        esp_netif_br_glue_add_wifi_port(s_br_glue, s_ap_netif),
        TAG,
        "Failed to add SoftAP to bridge");

    ESP_RETURN_ON_ERROR(
        esp_netif_attach(s_br_netif, s_br_glue),
        TAG,
        "Failed to attach BR0");

    /*
     * lwIP performs the forwarding, so the EMAC must accept frames whose
     * destination MAC belongs to clients behind the Wi-Fi bridge port.
     */
    bool promiscuous = true;

    ESP_RETURN_ON_ERROR(
        esp_eth_ioctl(eth_handle,
                      ETH_CMD_S_PROMISCUOUS,
                      &promiscuous),
        TAG,
        "Failed to enable Ethernet promiscuous mode");

    ESP_RETURN_ON_ERROR(mdns_register_netif(s_br_netif), TAG,
                        "Failed to register BR0 with mDNS");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID,
                        bridge_event, NULL), TAG, "Failed to register bridge Ethernet events");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                        bridge_event, NULL), TAG, "Failed to register bridge Wi-Fi events");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID,
                        bridge_event, NULL), TAG, "Failed to register bridge IP events");
    s_ready = true;

    ESP_LOGI(TAG,
             "L2 bridge prepared: Ethernet + SoftAP -> BR0");

    return ESP_OK;
}

esp_err_t donglem_bridge_start_wifi(void)
{
    if (!donglem_bridge_should_start()) {
        return ESP_OK;
    }

    if (!s_ready || !s_wifi_initialized ||
        s_br_netif == NULL ||
        s_ap_netif == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    if (s_wifi_started) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(
        esp_wifi_start(),
        TAG,
        "Failed to start bridged SoftAP");

    s_wifi_started = true;

    ESP_LOGI(TAG, "Bridged SoftAP started");

    return ESP_OK;
}

esp_netif_t *donglem_bridge_get_netif(void)
{
    return s_ready ? s_br_netif : NULL;
}

// Startup containment only; no bridge port removal API is assumed. The launcher
// must not start this AP or initialize Wi-Fi again after partial AP preparation.
void donglem_bridge_quiesce(void)
{
    s_ready = false;
    if (s_br_netif) {
        esp_netif_action_disconnected(s_br_netif, NULL, 0, NULL);
    }
    if (s_ap_netif) {
        esp_netif_action_disconnected(s_ap_netif, NULL, 0, NULL);
    }
}

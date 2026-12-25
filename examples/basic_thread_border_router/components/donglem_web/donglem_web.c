#include <string.h>

#include "cJSON.h"
#include "donglem_backbone.h"
#include "donglem_network_config.h"
#include "donglem_web.h"
#include "esp_br_web.h"
#include "esp_check.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_ot_wifi_cmd.h"

static const char *TAG = "donglem_web";

static bool valid_ipv4_string(const char *value)
{
    if (value == NULL || value[0] == '\0') {
        return false;
    }

    esp_ip4_addr_t addr = {0};
    return esp_netif_str_to_ip4(value, &addr) == ESP_OK;
}

static esp_err_t send_json(httpd_req_t *req, cJSON *root)
{
    char *json = cJSON_PrintUnformatted(root);
    if (json == NULL) {
        return ESP_ERR_NO_MEM;
    }

    httpd_resp_set_type(req, "application/json");
    esp_err_t err = httpd_resp_sendstr(req, json);

    cJSON_free(json);
    return err;
}

static esp_err_t infrastructure_get_handler(httpd_req_t *req)
{
    donglem_network_config_t config;
    ESP_RETURN_ON_ERROR(donglem_network_config_load(&config),
                        TAG,
                        "Failed to load network config");

    cJSON *root = cJSON_CreateObject();
    if (root == NULL) {
        return ESP_ERR_NO_MEM;
    }

    char hostname[DONGLEM_HOSTNAME_MAX_LEN] = {0};
    ESP_RETURN_ON_ERROR(
        donglem_network_config_get_effective_hostname(
            hostname,
            sizeof(hostname)),
        TAG,
        "Failed to determine effective hostname");

    cJSON_AddStringToObject(root, "hostname", hostname);
    cJSON_AddBoolToObject(root,
                          "hostnameConfigured",
                          config.hostname[0] != '\0');

    donglem_backbone_status_t backbone = {0};
    ESP_RETURN_ON_ERROR(
        donglem_backbone_get_status(&backbone),
        TAG,
        "Failed to get backbone status");

    cJSON_AddStringToObject(
        root,
        "activeBackbone",
        donglem_backbone_type_name(backbone.active));

    cJSON *ethernet = cJSON_AddObjectToObject(root, "ethernet");
    cJSON_AddBoolToObject(root, "bindingFault", backbone.binding_fault);
    cJSON_AddBoolToObject(root, "ethernetStartFault", backbone.ethernet_start_fault);
    cJSON_AddBoolToObject(ethernet, "dhcp", config.eth_dhcp);
    cJSON_AddStringToObject(ethernet, "ip", config.eth_ip);
    cJSON_AddStringToObject(ethernet, "netmask", config.eth_netmask);
    cJSON_AddStringToObject(ethernet, "gateway", config.eth_gateway);
    cJSON_AddStringToObject(ethernet, "dns", config.eth_dns);

    cJSON *eth_status =
        cJSON_AddObjectToObject(ethernet, "status");

    cJSON_AddBoolToObject(
        eth_status,
        "link",
        backbone.ethernet_link);

    cJSON_AddBoolToObject(
        eth_status,
        "hasIp",
        backbone.ethernet_has_ip);

    cJSON_AddBoolToObject(
        eth_status,
        "active",
        backbone.active == DONGLEM_BACKBONE_ETHERNET);

    cJSON_AddStringToObject(
        eth_status,
        "ip",
        backbone.ethernet_ip);

    cJSON_AddStringToObject(
        eth_status,
        "netmask",
        backbone.ethernet_netmask);

    cJSON_AddStringToObject(
        eth_status,
        "gateway",
        backbone.ethernet_gateway);

    cJSON_AddStringToObject(
        eth_status,
        "dns",
        backbone.ethernet_dns);

    cJSON *wifi = cJSON_AddObjectToObject(root, "wifi");
    cJSON_AddNumberToObject(wifi, "mode", config.wifi_mode);

    char wifi_ssid[33] = {0};
    bool wifi_configured =
        esp_ot_wifi_config_get_ssid(wifi_ssid) == ESP_OK &&
        wifi_ssid[0] != '\0';

    cJSON_AddBoolToObject(wifi, "configured", wifi_configured);
    cJSON_AddStringToObject(wifi, "ssid",
                            wifi_configured ? wifi_ssid : "");
    cJSON_AddBoolToObject(wifi,
                          "hasIp",
                          backbone.wifi_has_ip);
    cJSON_AddBoolToObject(
        wifi,
        "active",
        backbone.active == DONGLEM_BACKBONE_WIFI);

    cJSON *ap = cJSON_AddObjectToObject(root, "ap");
    cJSON_AddStringToObject(ap, "ssid", config.ap_ssid);
    cJSON_AddNumberToObject(ap, "channel", config.ap_channel);
    cJSON_AddBoolToObject(ap, "hidden", config.ap_hidden);
    cJSON_AddBoolToObject(ap, "isolation", config.ap_isolation);
    cJSON_AddNumberToObject(ap, "maxClients", config.ap_max_clients);

    esp_err_t err = send_json(req, root);
    cJSON_Delete(root);

    return err;
}

static esp_err_t hostname_post_handler(httpd_req_t *req)
{
    char body[128];

    if (req->content_len <= 0 || req->content_len >= sizeof(body)) {
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "Invalid request body");
        return ESP_FAIL;
    }

    int received = httpd_req_recv(req, body, req->content_len);
    if (received <= 0) {
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "Failed to read request body");
        return ESP_FAIL;
    }

    body[received] = '\0';

    cJSON *root = cJSON_Parse(body);
    if (root == NULL) {
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "Invalid JSON");
        return ESP_FAIL;
    }

    cJSON *hostname = cJSON_GetObjectItemCaseSensitive(root, "hostname");
    if (!cJSON_IsString(hostname) || hostname->valuestring == NULL) {
        cJSON_Delete(root);
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "hostname must be a string");
        return ESP_FAIL;
    }

    size_t len = strlen(hostname->valuestring);
    if (len >= DONGLEM_HOSTNAME_MAX_LEN) {
        cJSON_Delete(root);
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "hostname too long");
        return ESP_FAIL;
    }

    donglem_network_config_t config;
    esp_err_t err = donglem_network_config_load(&config);
    if (err != ESP_OK) {
        cJSON_Delete(root);
        return err;
    }

    strlcpy(config.hostname,
            hostname->valuestring,
            sizeof(config.hostname));

    err = donglem_network_config_save(&config);
    cJSON_Delete(root);

    if (err != ESP_OK) {
        return err;
    }

    cJSON *response = cJSON_CreateObject();
    if (response == NULL) {
        return ESP_ERR_NO_MEM;
    }

    cJSON_AddBoolToObject(response, "saved", true);
    cJSON_AddBoolToObject(response, "rebootRequired", true);

    err = send_json(req, response);
    cJSON_Delete(response);

    return err;
}

static esp_err_t ethernet_post_handler(httpd_req_t *req)
{
    char body[256];

    if (req->content_len <= 0 || req->content_len >= sizeof(body)) {
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "Invalid request body");
        return ESP_FAIL;
    }

    int received = httpd_req_recv(req, body, req->content_len);
    if (received <= 0) {
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "Failed to read request body");
        return ESP_FAIL;
    }

    body[received] = '\0';

    cJSON *root = cJSON_Parse(body);
    if (root == NULL) {
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "Invalid JSON");
        return ESP_FAIL;
    }

    cJSON *dhcp = cJSON_GetObjectItemCaseSensitive(root, "dhcp");
    if (!cJSON_IsBool(dhcp)) {
        cJSON_Delete(root);
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "dhcp must be a boolean");
        return ESP_FAIL;
    }

    donglem_network_config_t config;
    esp_err_t err = donglem_network_config_load(&config);
    if (err != ESP_OK) {
        cJSON_Delete(root);
        return err;
    }

    config.eth_dhcp = cJSON_IsTrue(dhcp);

    if (!config.eth_dhcp) {
        cJSON *ip = cJSON_GetObjectItemCaseSensitive(root, "ip");
        cJSON *netmask = cJSON_GetObjectItemCaseSensitive(root, "netmask");
        cJSON *gateway = cJSON_GetObjectItemCaseSensitive(root, "gateway");
        cJSON *dns = cJSON_GetObjectItemCaseSensitive(root, "dns");

        if (!cJSON_IsString(ip) ||
            !cJSON_IsString(netmask) ||
            !cJSON_IsString(gateway) ||
            !cJSON_IsString(dns) ||
            ip->valuestring == NULL ||
            netmask->valuestring == NULL ||
            gateway->valuestring == NULL ||
            dns->valuestring == NULL) {
            cJSON_Delete(root);
            httpd_resp_send_err(req,
                                HTTPD_400_BAD_REQUEST,
                                "Static Ethernet fields must be strings");
            return ESP_FAIL;
        }

        if (!valid_ipv4_string(ip->valuestring) ||
            !valid_ipv4_string(netmask->valuestring) ||
            !valid_ipv4_string(gateway->valuestring) ||
            (dns->valuestring[0] != '\0' &&
             !valid_ipv4_string(dns->valuestring))) {
            cJSON_Delete(root);
            httpd_resp_send_err(req,
                                HTTPD_400_BAD_REQUEST,
                                "Invalid static IPv4 configuration");
            return ESP_FAIL;
        }

        strlcpy(config.eth_ip,
                ip->valuestring,
                sizeof(config.eth_ip));

        strlcpy(config.eth_netmask,
                netmask->valuestring,
                sizeof(config.eth_netmask));

        strlcpy(config.eth_gateway,
                gateway->valuestring,
                sizeof(config.eth_gateway));

        strlcpy(config.eth_dns,
                dns->valuestring,
                sizeof(config.eth_dns));
    }

    err = donglem_network_config_save(&config);
    cJSON_Delete(root);

    if (err != ESP_OK) {
        httpd_resp_send_err(req,
                            HTTPD_500_INTERNAL_SERVER_ERROR,
                            "Failed to save Ethernet configuration");
        return err;
    }

    cJSON *response = cJSON_CreateObject();
    if (response == NULL) {
        return ESP_ERR_NO_MEM;
    }

    cJSON_AddBoolToObject(response, "saved", true);
    cJSON_AddBoolToObject(response, "rebootRequired", true);

    err = send_json(req, response);
    cJSON_Delete(response);

    return err;
}

static esp_err_t wifi_post_handler(httpd_req_t *req)
{
    char body[256];

    if (req->content_len <= 0 || req->content_len >= sizeof(body)) {
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "Invalid request body");
        return ESP_FAIL;
    }

    int received = httpd_req_recv(req, body, req->content_len);
    if (received <= 0) {
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "Failed to read request body");
        return ESP_FAIL;
    }

    body[received] = '\0';

    cJSON *root = cJSON_Parse(body);
    if (root == NULL) {
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "Invalid JSON");
        return ESP_FAIL;
    }

    cJSON *ssid = cJSON_GetObjectItemCaseSensitive(root, "ssid");
    cJSON *password = cJSON_GetObjectItemCaseSensitive(root, "password");

    if (!cJSON_IsString(ssid) ||
        ssid->valuestring == NULL ||
        ssid->valuestring[0] == '\0') {
        cJSON_Delete(root);
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "ssid must be a non-empty string");
        return ESP_FAIL;
    }

    if (strlen(ssid->valuestring) > 32) {
        cJSON_Delete(root);
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "ssid too long");
        return ESP_FAIL;
    }

    if (password != NULL && !cJSON_IsString(password)) {
        cJSON_Delete(root);
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "password must be a string");
        return ESP_FAIL;
    }

    if (cJSON_IsString(password) &&
        password->valuestring != NULL &&
        strlen(password->valuestring) > 64) {
        cJSON_Delete(root);
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "password too long");
        return ESP_FAIL;
    }

    esp_err_t err = esp_ot_wifi_config_set_ssid(ssid->valuestring);
    if (err != ESP_OK) {
        cJSON_Delete(root);
        httpd_resp_send_err(req,
                            HTTPD_500_INTERNAL_SERVER_ERROR,
                            "Failed to save Wi-Fi SSID");
        return err;
    }

    /*
     * An omitted or empty password means retain the existing password.
     * Clearing credentials will be provided by an explicit endpoint.
     */
    if (cJSON_IsString(password) &&
        password->valuestring != NULL &&
        password->valuestring[0] != '\0') {
        err = esp_ot_wifi_config_set_password(password->valuestring);
        if (err != ESP_OK) {
            cJSON_Delete(root);
            httpd_resp_send_err(req,
                                HTTPD_500_INTERNAL_SERVER_ERROR,
                                "Failed to save Wi-Fi password");
            return err;
        }
    }

    cJSON_Delete(root);

    cJSON *response = cJSON_CreateObject();
    if (response == NULL) {
        return ESP_ERR_NO_MEM;
    }

    cJSON_AddBoolToObject(response, "saved", true);
    cJSON_AddBoolToObject(response, "rebootRequired", true);

    err = send_json(req, response);
    cJSON_Delete(response);

    return err;
}


static esp_err_t ap_post_handler(httpd_req_t *req)
{
    char body[384];

    if (req->content_len <= 0 || req->content_len >= sizeof(body)) {
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "Invalid request body");
        return ESP_FAIL;
    }

    int received = httpd_req_recv(req, body, req->content_len);
    if (received <= 0) {
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "Failed to read request body");
        return ESP_FAIL;
    }

    body[received] = '\0';

    cJSON *root = cJSON_Parse(body);
    if (root == NULL) {
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "Invalid JSON");
        return ESP_FAIL;
    }

    cJSON *mode = cJSON_GetObjectItemCaseSensitive(root, "mode");
    cJSON *ssid = cJSON_GetObjectItemCaseSensitive(root, "ssid");
    cJSON *password = cJSON_GetObjectItemCaseSensitive(root, "password");
    cJSON *channel = cJSON_GetObjectItemCaseSensitive(root, "channel");
    cJSON *hidden = cJSON_GetObjectItemCaseSensitive(root, "hidden");
    cJSON *isolation = cJSON_GetObjectItemCaseSensitive(root, "isolation");
    cJSON *max_clients = cJSON_GetObjectItemCaseSensitive(root, "maxClients");

    if (!cJSON_IsNumber(mode) ||
        mode->valueint < DONGLEM_WIFI_MODE_OFF ||
        mode->valueint > DONGLEM_WIFI_MODE_STA_AP) {
        cJSON_Delete(root);
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "Invalid Wi-Fi mode");
        return ESP_FAIL;
    }

    bool ap_enabled =
        mode->valueint == DONGLEM_WIFI_MODE_AP ||
        mode->valueint == DONGLEM_WIFI_MODE_STA_AP;

    if (ap_enabled &&
        (!cJSON_IsString(ssid) ||
         ssid->valuestring == NULL ||
         ssid->valuestring[0] == '\0' ||
         strlen(ssid->valuestring) > 32)) {
        cJSON_Delete(root);
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "AP SSID must contain 1-32 characters");
        return ESP_FAIL;
    }

    if (password != NULL && !cJSON_IsString(password)) {
        cJSON_Delete(root);
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "password must be a string");
        return ESP_FAIL;
    }

    if (cJSON_IsString(password) &&
        password->valuestring != NULL &&
        strlen(password->valuestring) > 64) {
        cJSON_Delete(root);
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "password too long");
        return ESP_FAIL;
    }

    /*
     * An AP password may either be omitted/blank (retain the stored password)
     * or contain a WPA2 PSK of at least 8 characters.
     *
     * An open AP can be added later as an explicit security choice rather
     * than overloading a blank password with two meanings.
     */
    if (cJSON_IsString(password) &&
        password->valuestring != NULL &&
        password->valuestring[0] != '\0' &&
        strlen(password->valuestring) < 8) {
        cJSON_Delete(root);
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "AP password must contain at least 8 characters");
        return ESP_FAIL;
    }

    if (!cJSON_IsNumber(channel) ||
        channel->valueint < 1 ||
        channel->valueint > 13) {
        cJSON_Delete(root);
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "AP channel must be between 1 and 13");
        return ESP_FAIL;
    }

    if (!cJSON_IsBool(hidden) ||
        !cJSON_IsBool(isolation) ||
        !cJSON_IsNumber(max_clients) ||
        max_clients->valueint < 1 ||
        max_clients->valueint > 10) {
        cJSON_Delete(root);
        httpd_resp_send_err(req,
                            HTTPD_400_BAD_REQUEST,
                            "Invalid AP options");
        return ESP_FAIL;
    }

    donglem_network_config_t config;
    esp_err_t err = donglem_network_config_load(&config);
    if (err != ESP_OK) {
        cJSON_Delete(root);
        return err;
    }

    config.wifi_mode = (donglem_wifi_mode_t)mode->valueint;

    if (cJSON_IsString(ssid) && ssid->valuestring != NULL) {
        strlcpy(config.ap_ssid,
                ssid->valuestring,
                sizeof(config.ap_ssid));
    }

    /*
     * As with STA credentials, blank means retain the stored password.
     * The password is deliberately never returned by GET /infrastructure.
     */
    if (cJSON_IsString(password) &&
        password->valuestring != NULL &&
        password->valuestring[0] != '\0') {
        strlcpy(config.ap_password,
                password->valuestring,
                sizeof(config.ap_password));
    }

    config.ap_channel = channel->valueint;
    config.ap_hidden = cJSON_IsTrue(hidden);
    config.ap_isolation = cJSON_IsTrue(isolation);
    config.ap_max_clients = max_clients->valueint;

    err = donglem_network_config_save(&config);
    cJSON_Delete(root);

    if (err != ESP_OK) {
        httpd_resp_send_err(req,
                            HTTPD_500_INTERNAL_SERVER_ERROR,
                            "Failed to save AP configuration");
        return err;
    }

    cJSON *response = cJSON_CreateObject();
    if (response == NULL) {
        return ESP_ERR_NO_MEM;
    }

    cJSON_AddBoolToObject(response, "saved", true);
    cJSON_AddBoolToObject(response, "rebootRequired", true);

    err = send_json(req, response);
    cJSON_Delete(response);

    return err;
}


static const httpd_uri_t s_handlers[] = {
    {
        .uri = "/infrastructure",
        .method = HTTP_GET,
        .handler = infrastructure_get_handler,
        .user_ctx = NULL,
    },
    {
        .uri = "/infrastructure/hostname",
        .method = HTTP_POST,
        .handler = hostname_post_handler,
        .user_ctx = NULL,
    },
    {
        .uri = "/infrastructure/wifi",
        .method = HTTP_POST,
        .handler = wifi_post_handler,
        .user_ctx = NULL,
    },
    {
        .uri = "/infrastructure/ethernet",
        .method = HTTP_POST,
        .handler = ethernet_post_handler,
        .user_ctx = NULL,
    },
    {
        .uri = "/infrastructure/ap",
        .method = HTTP_POST,
        .handler = ap_post_handler,
        .user_ctx = NULL,
    },
};

esp_err_t donglem_web_init(void)
{
    return esp_br_web_register_uri_handlers(
        s_handlers,
        sizeof(s_handlers) / sizeof(s_handlers[0]));
}

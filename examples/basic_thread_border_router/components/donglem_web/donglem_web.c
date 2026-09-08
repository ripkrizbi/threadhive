#include <string.h>

#include "cJSON.h"
#include "donglem_network_config.h"
#include "donglem_web.h"
#include "esp_br_web.h"
#include "esp_check.h"
#include "esp_http_server.h"
#include "esp_log.h"

static const char *TAG = "donglem_web";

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

    cJSON_AddStringToObject(root, "hostname", config.hostname);
    cJSON_AddBoolToObject(root,
                          "hostnameConfigured",
                          config.hostname[0] != '\0');

    cJSON *ethernet = cJSON_AddObjectToObject(root, "ethernet");
    cJSON_AddBoolToObject(ethernet, "dhcp", config.eth_dhcp);

    cJSON *wifi = cJSON_AddObjectToObject(root, "wifi");
    cJSON_AddNumberToObject(wifi, "mode", config.wifi_mode);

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
};

esp_err_t donglem_web_init(void)
{
    return esp_br_web_register_uri_handlers(
        s_handlers,
        sizeof(s_handlers) / sizeof(s_handlers[0]));
}

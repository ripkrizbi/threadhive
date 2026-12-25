#pragma once

#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t donglem_ethernet_start(void);

typedef enum {
    DONGLEM_BACKBONE_NONE = 0,
    DONGLEM_BACKBONE_ETHERNET,
    DONGLEM_BACKBONE_WIFI,
} donglem_backbone_type_t;

typedef struct {
    donglem_backbone_type_t active;

    bool binding_fault;
    bool ethernet_start_fault;
    bool ethernet_link;
    bool ethernet_has_ip;

    char ethernet_ip[16];
    char ethernet_netmask[16];
    char ethernet_gateway[16];
    char ethernet_dns[16];

    bool wifi_has_ip;
} donglem_backbone_status_t;

esp_err_t donglem_backbone_init(void);

esp_err_t donglem_backbone_get_status(
    donglem_backbone_status_t *status);

const char *donglem_backbone_type_name(
    donglem_backbone_type_t type);

#ifdef __cplusplus
}
#endif

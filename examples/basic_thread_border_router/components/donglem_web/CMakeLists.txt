idf_component_register(
    SRCS "donglem_web.c"
    INCLUDE_DIRS "include"
    REQUIRES
        esp_http_server
        esp_netif
        esp_ot_br_server
        espressif__cjson
        openthread
        donglem_network_config
        donglem_backbone
        espressif__esp_ot_cli_extension
)

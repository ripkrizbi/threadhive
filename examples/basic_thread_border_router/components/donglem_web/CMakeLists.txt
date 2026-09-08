idf_component_register(
    SRCS "donglem_web.c"
    INCLUDE_DIRS "include"
    REQUIRES
        esp_http_server
        esp_ot_br_server
        json
        donglem_network_config
)

idf_component_register(
    SRCS "donglem_wifi.c"
    INCLUDE_DIRS "include"
    REQUIRES
        donglem_network_config
        esp_wifi
        esp_netif
)

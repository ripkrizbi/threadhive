idf_component_register(
    SRCS "donglem_bridge.c"
    INCLUDE_DIRS "include"
    REQUIRES
        donglem_network_config
        esp_eth
        esp_netif
        esp_wifi
        espressif__mdns
        protocol_examples_common
)

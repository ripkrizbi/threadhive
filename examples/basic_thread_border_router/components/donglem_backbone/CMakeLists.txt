idf_component_register(
    SRCS "donglem_backbone.c"
    INCLUDE_DIRS "include"
    REQUIRES
        esp_event
        esp_eth
        esp_netif
        esp_wifi
        donglem_network_config
        donglem_bridge
        openthread
        protocol_examples_common
    PRIV_REQUIRES
        espressif__ethernet_init
        espressif__esp_ot_cli_extension
)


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


# Capture only the BR init registration; retain the exact pinned archive.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=otSetStateChangedCallback" "-Wl,--wrap=nat64_init")

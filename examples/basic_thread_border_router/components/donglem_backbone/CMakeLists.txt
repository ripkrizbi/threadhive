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


# Intercept only what idf61_binding.h documents; retain the exact pinned archive.
target_link_libraries(${COMPONENT_LIB} INTERFACE
    "-Wl,--wrap=otSetStateChangedCallback"
    "-Wl,--wrap=nat64_init"
    "-Wl,--wrap=esp_openthread_get_lwip_backbone_netif"
    "-Wl,--wrap=esp_openthread_multicast_router_init"
    "-Wl,--wrap=esp_openthread_multicast_router_deinit"
    "-Wl,--wrap=esp_netif_tcpip_exec")

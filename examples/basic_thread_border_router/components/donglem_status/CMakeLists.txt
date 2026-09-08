idf_component_register(
    SRCS "donglem_status.c"
    INCLUDE_DIRS "include"
    REQUIRES
        donglem_led
        esp_event
        esp_eth
        esp_netif
        openthread
        freertos
)

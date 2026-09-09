idf_component_register(
    SRCS "donglem_network_config.c"
    INCLUDE_DIRS "include"
    REQUIRES
        esp_hw_support
        nvs_flash
)

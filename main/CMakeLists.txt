idf_component_register(SRCS "app_main.c" "console_cmds.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES control settings net relay_driver door_logic matter_bridge homekit_bridge
                                     console nvs_flash app_update esp_timer spi_flash esp_app_format)

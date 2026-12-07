idf_component_register(SRCS "app_main.c" "console_cmds.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES control settings net web_ui updater relay_driver door_logic matter_bridge homekit_bridge
                                     console nvs_flash app_update esp_timer esp_driver_gpio spi_flash esp_app_format)

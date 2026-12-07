idf_component_register(SRCS "app_main.c" "control.c" "indicators.c" "console_cmds.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES relay_driver door_logic matter_bridge homekit_bridge console nvs_flash app_update
                                     esp_timer esp_driver_ledc spi_flash esp_app_format)

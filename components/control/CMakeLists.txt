idf_component_register(SRCS "control.c" "indicators.c"
                       INCLUDE_DIRS "include"
                       REQUIRES relay_driver door_logic settings
                       PRIV_REQUIRES esp_timer esp_driver_gpio esp_driver_ledc led_strip)

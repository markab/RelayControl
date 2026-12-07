idf_component_register(SRCS "relay_logic.c" "relay_driver.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES esp_driver_gpio esp_system)

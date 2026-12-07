idf_component_register(SRCS "settings.c" "identity.c"
                       INCLUDE_DIRS "include"
                       REQUIRES door_logic cjson
                       PRIV_REQUIRES nvs_flash esp_hw_support esp_system log)

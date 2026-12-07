idf_component_register(SRCS "homekit_bridge.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES esp_hap_core esp_hap_apple_profiles control settings nvs_flash esp_app_format log)

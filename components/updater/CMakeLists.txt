idf_component_register(SRCS "updater.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES app_update bootloader_support esp_app_format esp_http_client esp-tls mbedtls
                                     cjson log)

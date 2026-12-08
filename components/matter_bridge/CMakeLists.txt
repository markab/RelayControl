idf_component_register(SRCS "matter_bridge.cpp"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES esp_matter esp_timer control settings net nvs_flash log)

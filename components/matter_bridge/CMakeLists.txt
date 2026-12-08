idf_component_register(SRCS "matter_bridge.cpp"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES esp_matter control settings net nvs_flash log)

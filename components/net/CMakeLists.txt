idf_component_register(SRCS "net.c" "mdns_shim.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES esp_wifi esp_netif esp_event esp_timer settings mdns log)
# Matter and HomeKit both start the one mDNS responder, and the second start fails;
# HomeKit also renames the host "MyHost". mdns_shim.c makes both harmless.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=mdns_init" "-Wl,--wrap=mdns_hostname_set")

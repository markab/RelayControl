idf_component_register(SRCS "web_ui.c" "web_auth.c" "web_api.c" "web_qr.c" "web_remote.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES esp_http_server mbedtls nvs_flash esp_timer esp_system esp_app_format app_update log lwip
                                     settings control net updater homekit_bridge matter_bridge cjson qrcode)

# The page (web/), gzipped at build time and embedded: served with Content-Encoding: gzip.
idf_build_get_property(python PYTHON)
set(web_src "${CMAKE_CURRENT_LIST_DIR}/../../web")
set(gz_files)
foreach(f index.html app.js app.css)
    set(out "${CMAKE_CURRENT_BINARY_DIR}/${f}.gz")
    add_custom_command(OUTPUT "${out}"
        COMMAND "${python}" -c "import gzip,sys;open(sys.argv[2],'wb').write(gzip.compress(open(sys.argv[1],'rb').read(),9,mtime=0))" "${web_src}/${f}" "${out}"
        DEPENDS "${web_src}/${f}"
        VERBATIM)
    list(APPEND gz_files "${out}")
endforeach()
add_custom_target(web_ui_gzip DEPENDS ${gz_files})
add_dependencies(${COMPONENT_LIB} web_ui_gzip)
foreach(out ${gz_files})
    target_add_binary_data(${COMPONENT_LIB} "${out}" BINARY)
endforeach()

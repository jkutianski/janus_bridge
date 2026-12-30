set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/Kconfig.projbuild")

idf_component_register(
    SRCS "app_main.cpp" "tuya_bridge.cpp" "tuya_protocol.cpp" "device_storage.cpp" "storage_startup.cpp" "dp_profiles.cpp" "web_server.cpp" "web_tls.cpp" "web_auth.cpp" "ota_update.cpp" "oled_display.cpp" "oled_settings.cpp" "matter_service.cpp" "recent_error.cpp" "status_led.cpp" "status_led_settings.cpp"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_https_server mbedtls nvs_flash esp_netif esp_lcd esp_driver_i2c esp_driver_rmt app_update bootloader_support spi_flash esp_partition
    EMBED_FILES "../web/index.html"
                "../web/auth.html"
                "../web/recovery.html"
                "../web/auth.js"
                "../web/favicon.svg"
                "../web/styles.css"
                "../web/app.js"
                "../web/qrcode.min.js"
    EMBED_TXTFILES "../profiles/profiles.json"
)
target_compile_definitions(${COMPONENT_LIB} PRIVATE LOG_LOCAL_LEVEL=ESP_LOG_DEBUG)
target_link_libraries(${COMPONENT_LIB} "-u bridge_ota_image_marker")

idf_build_get_property(python PYTHON)
set(categories_header "${CMAKE_CURRENT_BINARY_DIR}/category_profiles_generated.h")
add_custom_command(
    OUTPUT "${categories_header}"
    COMMAND "${python}" "${CMAKE_CURRENT_LIST_DIR}/../profiles/generate_categories.py"
            "${CMAKE_CURRENT_LIST_DIR}/../profiles/categories.json"
            "${CMAKE_CURRENT_LIST_DIR}/../profiles/profiles.json"
            "${categories_header}"
    DEPENDS "${CMAKE_CURRENT_LIST_DIR}/../profiles/generate_categories.py"
            "${CMAKE_CURRENT_LIST_DIR}/../profiles/categories.json"
            "${CMAKE_CURRENT_LIST_DIR}/../profiles/profiles.json"
    VERBATIM
)
add_custom_target(generate_category_profiles DEPENDS "${categories_header}")
add_dependencies(${COMPONENT_LIB} generate_category_profiles)
target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

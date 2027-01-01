set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/Kconfig.projbuild")

find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(WEB_GZIP_ASSETS
    index.html
    auth.html
    recovery.html
    auth.js
    favicon.svg
    styles.css
    app.js
    qrcode.min.js
)
set(WEB_GZIP_OUTPUTS)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/gzip")
foreach(asset IN LISTS WEB_GZIP_ASSETS)
    set(asset_source "${CMAKE_CURRENT_LIST_DIR}/../web/${asset}")
    set(asset_output "${CMAKE_CURRENT_BINARY_DIR}/gzip/${asset}.gz")
    execute_process(
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/gzip_web_asset.py"
                "${asset_source}" "${asset_output}"
        RESULT_VARIABLE gzip_result
    )
    if(NOT gzip_result EQUAL 0)
        message(FATAL_ERROR "Failed to gzip web asset ${asset}")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${asset_source}" "${CMAKE_CURRENT_LIST_DIR}/gzip_web_asset.py")
    list(APPEND WEB_GZIP_OUTPUTS "${asset_output}")
endforeach()

idf_component_register(
    SRCS "app_main.cpp" "tuya_bridge.cpp" "tuya_protocol.cpp" "device_storage.cpp" "device_mappings.cpp" "storage_startup.cpp" "web_assets.cpp" "web_server.cpp" "web_tls.cpp" "web_auth.cpp" "ota_update.cpp" "oled_display.cpp" "oled_settings.cpp" "matter_service.cpp" "recent_error.cpp" "status_led.cpp" "status_led_settings.cpp"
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
                ${WEB_GZIP_OUTPUTS}
    EMBED_TXTFILES "../profiles/mapping_rules.json"
)
target_compile_definitions(${COMPONENT_LIB} PRIVATE LOG_LOCAL_LEVEL=ESP_LOG_DEBUG)
target_link_libraries(${COMPONENT_LIB} "-u bridge_ota_image_marker")

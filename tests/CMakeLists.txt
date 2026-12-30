cmake_minimum_required(VERSION 3.16)
project(tuya_protocol_tests LANGUAGES C CXX)

if(NOT DEFINED ENV{IDF_PATH})
    message(FATAL_ERROR "Set IDF_PATH to an ESP-IDF installation")
endif()

set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory("$ENV{IDF_PATH}/components/mbedtls/mbedtls"
                 "${CMAKE_CURRENT_BINARY_DIR}/mbedtls" EXCLUDE_FROM_ALL)

add_executable(tuya_protocol_test tuya_protocol_test.cpp ../main/tuya_protocol.cpp)
target_include_directories(tuya_protocol_test PRIVATE . ../main)
target_link_libraries(tuya_protocol_test PRIVATE mbedcrypto)
enable_testing()
add_test(NAME tuya_protocol_test COMMAND tuya_protocol_test)

add_executable(tuya_liveness_test tuya_liveness_test.cpp)
target_include_directories(tuya_liveness_test PRIVATE ../main)
add_test(NAME tuya_liveness_test COMMAND tuya_liveness_test)

add_executable(tuya_discovery_test tuya_discovery_test.cpp
    ../managed_components/espressif__cjson/cJSON/cJSON.c)
target_compile_features(tuya_discovery_test PRIVATE cxx_std_17)
target_include_directories(tuya_discovery_test PRIVATE ../main
    ../managed_components/espressif__cjson/cJSON)
add_test(NAME tuya_discovery_test COMMAND tuya_discovery_test)

find_package(Threads REQUIRED)
add_executable(device_operation_gate_test device_operation_gate_test.cpp)
target_compile_features(device_operation_gate_test PRIVATE cxx_std_17)
target_include_directories(device_operation_gate_test PRIVATE ../main)
target_link_libraries(device_operation_gate_test PRIVATE Threads::Threads)
add_test(NAME device_operation_gate_test COMMAND device_operation_gate_test)

add_executable(device_storage_test device_storage_test.cpp ../main/device_storage.cpp)
target_compile_features(device_storage_test PRIVATE cxx_std_17)
target_include_directories(device_storage_test PRIVATE device_storage_stubs web_auth_stubs ../main)
add_test(NAME device_storage_test COMMAND device_storage_test)

add_executable(storage_startup_test storage_startup_test.cpp ../main/storage_startup.cpp)
target_compile_features(storage_startup_test PRIVATE cxx_std_17)
target_include_directories(storage_startup_test PRIVATE storage_startup_stubs web_auth_stubs ../main)
add_test(NAME storage_startup_test COMMAND storage_startup_test)

add_executable(reconnect_policy_test reconnect_policy_test.cpp)
target_compile_features(reconnect_policy_test PRIVATE cxx_std_17)
target_include_directories(reconnect_policy_test PRIVATE ../main)
add_test(NAME reconnect_policy_test COMMAND reconnect_policy_test)

add_executable(oled_frame_test oled_frame_test.cpp
    ../managed_components/espressif__qrcode/qrcodegen.c)
target_compile_features(oled_frame_test PRIVATE cxx_std_17)
target_include_directories(oled_frame_test PRIVATE oled_stubs web_auth_stubs ../main
    ../managed_components/espressif__qrcode)
add_test(NAME oled_frame_test COMMAND oled_frame_test)

add_executable(oled_settings_test oled_settings_test.cpp ../main/oled_settings.cpp)
target_compile_features(oled_settings_test PRIVATE cxx_std_17)
target_include_directories(oled_settings_test PRIVATE web_auth_stubs ../main)
add_test(NAME oled_settings_test COMMAND oled_settings_test)

foreach(target status_led_test status_led_custom_defaults_test)
    add_executable(${target} status_led_test.cpp ../main/status_led_settings.cpp)
    target_compile_features(${target} PRIVATE cxx_std_17)
    target_include_directories(${target} PRIVATE led_stubs web_auth_stubs ../main)
    add_test(NAME ${target} COMMAND ${target})
endforeach()
target_compile_definitions(status_led_custom_defaults_test PRIVATE STATUS_LED_TEST_CUSTOM_DEFAULTS)

add_executable(boot_button_test boot_button_test.cpp)
target_compile_features(boot_button_test PRIVATE cxx_std_17)
target_include_directories(boot_button_test PRIVATE ../main)
add_test(NAME boot_button_test COMMAND boot_button_test)

add_executable(web_auth_test web_auth_test.cpp ../main/web_auth.cpp
    ../managed_components/espressif__cjson/cJSON/cJSON.c)
target_compile_features(web_auth_test PRIVATE cxx_std_17)
target_include_directories(web_auth_test PRIVATE web_auth_stubs ../main
    ../managed_components/espressif__cjson/cJSON)
target_link_libraries(web_auth_test PRIVATE mbedcrypto)
add_test(NAME web_auth_test COMMAND web_auth_test)

add_executable(ota_update_test ota_update_test.cpp ../main/ota_update.cpp)
target_compile_features(ota_update_test PRIVATE cxx_std_17)
target_compile_definitions(ota_update_test PRIVATE CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=1)
target_include_directories(ota_update_test PRIVATE ota_stubs web_auth_stubs ../main)
add_test(NAME ota_update_test COMMAND ota_update_test)

add_executable(recent_error_test recent_error_test.cpp)
target_compile_features(recent_error_test PRIVATE cxx_std_17)
target_include_directories(recent_error_test PRIVATE ../main)
add_test(NAME recent_error_test COMMAND recent_error_test)

add_executable(dp_profiles_test dp_profiles_test.cpp ../main/dp_profiles.cpp
    ../managed_components/espressif__cjson/cJSON/cJSON.c)
target_compile_features(dp_profiles_test PRIVATE cxx_std_17)
target_include_directories(dp_profiles_test PRIVATE ../main
    ../managed_components/espressif__cjson/cJSON)
add_test(NAME dp_profiles_test COMMAND dp_profiles_test "${CMAKE_CURRENT_SOURCE_DIR}/../profiles/profiles.json")

add_executable(dp_mapping_test dp_mapping_test.cpp)
target_compile_features(dp_mapping_test PRIVATE cxx_std_17)
target_include_directories(dp_mapping_test PRIVATE ../main)
add_test(NAME dp_mapping_test COMMAND dp_mapping_test)

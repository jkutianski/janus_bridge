#pragma once
#include <cstdint>
constexpr uint32_t ESP_APP_DESC_MAGIC_WORD = 0xABCD5432;
struct esp_app_desc_t {
    uint32_t magic_word;
    uint32_t secure_version;
    uint32_t reserved[2];
    char version[32];
    char project_name[32];
    uint8_t rest[176];
};
const esp_app_desc_t *esp_app_get_description();

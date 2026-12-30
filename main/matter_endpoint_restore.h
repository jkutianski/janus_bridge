#pragma once

#include <cstdint>
#include <esp_err.h>

namespace bridge {

template <typename Restore>
esp_err_t restore_matter_endpoints(uint16_t count, bool require_all, Restore restore)
{
    esp_err_t first_error = ESP_OK;
    for (uint16_t i = 0; i < count; ++i) {
        const esp_err_t err = restore(i);
        if (err != ESP_OK && first_error == ESP_OK) first_error = err;
    }
    return require_all ? first_error : ESP_OK;
}

}

#pragma once

#include <cstdint>
#include <esp_err.h>

namespace oled {

constexpr uint32_t default_timeout_seconds = 300;
constexpr uint32_t max_timeout_seconds = 86400;

esp_err_t initialize_settings();
esp_err_t get_timeout(uint32_t &seconds);
esp_err_t set_timeout(uint32_t seconds);

} // namespace oled

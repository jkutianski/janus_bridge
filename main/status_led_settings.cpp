#include "status_led.h"

#include <mutex>
#include <esp_log.h>
#include <nvs.h>

namespace bridge::led {
namespace {
constexpr char kTag[] = "led-settings";
constexpr unsigned kBaseCount = static_cast<unsigned>(State::idle);
constexpr size_t kBaseSize = 1 + kBaseCount * 5;
constexpr size_t kSize = 1 + state_count * 5;
std::mutex settings_mutex;
Settings current{};
bool loaded = false;

Settings defaults()
{
    return {{{0x0080ff, 30, Effect::breathe},
             {0xffa000, 30, Effect::blink},
             {0x0080ff, 30, Effect::blink},
             {0x8000ff, 30, Effect::breathe},
             {0xffa000, 30, Effect::breathe},
             {0x00ff00, 30, Effect::off},
             {0x0080ff, 30, Effect::off},
             {0x8000ff, 30, Effect::off}}};
}

void encode(const Settings &settings, uint8_t *data)
{
    data[0] = 2;
    for (unsigned i = 0; i < state_count; ++i) {
        const auto &s = settings.states[i];
        const unsigned p = 1 + i * 5;
        data[p] = static_cast<uint8_t>(s.color >> 16);
        data[p + 1] = static_cast<uint8_t>(s.color >> 8);
        data[p + 2] = static_cast<uint8_t>(s.color);
        data[p + 3] = s.brightness;
        data[p + 4] = static_cast<uint8_t>(s.effect);
    }
}

void decode(Settings &settings, unsigned start, unsigned count, const uint8_t *data)
{
    for (unsigned i = 0; i < count; ++i) {
        const unsigned p = 1 + i * 5;
        settings.states[start + i] = {(static_cast<uint32_t>(data[p]) << 16) |
                                      (static_cast<uint32_t>(data[p + 1]) << 8) | data[p + 2],
                                      data[p + 3], static_cast<Effect>(data[p + 4])};
    }
}

esp_err_t save(nvs_handle_t handle, const Settings &settings)
{
    uint8_t data[kSize]{};
    encode(settings, data);
    esp_err_t err = nvs_set_blob(handle, "profiles_v2", data, sizeof(data));
    if (err == ESP_OK) err = nvs_commit(handle);
    return err;
}
}

bool valid(const Settings &settings)
{
    for (const auto &s : settings.states) {
        if (s.color > 0xffffff || s.brightness > 100 ||
            static_cast<unsigned>(s.effect) > static_cast<unsigned>(Effect::breathe)) return false;
    }
    return true;
}

bool valid_for_save(const Settings &settings)
{
    if (!valid(settings)) return false;
    return static_cast<unsigned>(settings.states[static_cast<unsigned>(State::tuya)].effect) <=
               static_cast<unsigned>(Effect::solid) &&
           static_cast<unsigned>(settings.states[static_cast<unsigned>(State::matter)].effect) <=
               static_cast<unsigned>(Effect::solid);
}

esp_err_t initialize_settings()
{
    std::lock_guard<std::mutex> lock(settings_mutex);
    loaded = false;
    nvs_handle_t handle;
    esp_err_t err = nvs_open("status_led", NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Cannot open LED settings: %s", esp_err_to_name(err));
        return err;
    }
    uint8_t data[kSize]{};
    size_t size = sizeof(data);
    Settings settings = defaults();
    err = nvs_get_blob(handle, "profiles_v2", data, &size);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        uint8_t base[kBaseSize]{};
        size = sizeof(base);
        err = nvs_get_blob(handle, "profiles", base, &size);
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            err = save(handle, settings);
        } else if (err == ESP_OK) {
            if (size != sizeof(base) || base[0] != 1) err = ESP_ERR_INVALID_SIZE;
            else decode(settings, 0, kBaseCount, base);
        }
    } else if (err == ESP_OK) {
        if (size != sizeof(data) || data[0] != 2) err = ESP_ERR_INVALID_SIZE;
        else decode(settings, 0, state_count, data);
    }
    if (err == ESP_OK && !valid(settings)) err = ESP_ERR_INVALID_ARG;
    nvs_close(handle);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Cannot load LED settings: %s", esp_err_to_name(err));
        return err;
    }
    current = settings;
    loaded = true;
    return ESP_OK;
}

esp_err_t get_settings(Settings &settings)
{
    std::lock_guard<std::mutex> lock(settings_mutex);
    if (!loaded) return ESP_ERR_INVALID_STATE;
    settings = current;
    return ESP_OK;
}

esp_err_t set_settings(const Settings &settings)
{
    if (!valid_for_save(settings)) return ESP_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lock(settings_mutex);
    nvs_handle_t handle;
    esp_err_t err = nvs_open("status_led", NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        err = save(handle, settings);
        nvs_close(handle);
    }
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Cannot save LED settings: %s", esp_err_to_name(err));
        return err;
    }
    current = settings;
    loaded = true;
    return ESP_OK;
}
} // namespace bridge::led

#include "oled_settings.h"

#include <atomic>
#include <esp_log.h>
#include <nvs.h>

namespace oled {
namespace {

constexpr char kTag[] = "oled-settings";
constexpr char kNamespace[] = "oled";
constexpr char kTimeoutKey[] = "timeout_s";
std::atomic<uint32_t> timeout{0};
std::atomic<bool> valid{false};

} // namespace

esp_err_t initialize_settings()
{
    valid.store(false);
    nvs_handle_t handle;
    esp_err_t err = nvs_open(kNamespace, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Cannot open OLED settings: %s", esp_err_to_name(err));
        return err;
    }
    uint32_t seconds = 0;
    err = nvs_get_u32(handle, kTimeoutKey, &seconds);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        seconds = default_timeout_seconds;
        err = nvs_set_u32(handle, kTimeoutKey, seconds);
        if (err == ESP_OK) err = nvs_commit(handle);
    }
    nvs_close(handle);
    if (err == ESP_OK && seconds > max_timeout_seconds) err = ESP_ERR_INVALID_ARG;
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Cannot load OLED timeout: %s", esp_err_to_name(err));
        return err;
    }
    timeout.store(seconds);
    valid.store(true);
    return ESP_OK;
}

esp_err_t get_timeout(uint32_t &seconds)
{
    if (!valid.load()) return ESP_ERR_INVALID_STATE;
    seconds = timeout.load();
    return ESP_OK;
}

esp_err_t set_timeout(uint32_t seconds)
{
    if (seconds > max_timeout_seconds) return ESP_ERR_INVALID_ARG;
    nvs_handle_t handle;
    esp_err_t err = nvs_open(kNamespace, NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        err = nvs_set_u32(handle, kTimeoutKey, seconds);
        if (err == ESP_OK) err = nvs_commit(handle);
        nvs_close(handle);
    }
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Cannot save OLED timeout: %s", esp_err_to_name(err));
        return err;
    }
    timeout.store(seconds);
    valid.store(true);
    return ESP_OK;
}

} // namespace oled

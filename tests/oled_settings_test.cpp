#include <cassert>
#include <cstring>
#include "oled_settings.h"
#include <nvs.h>

namespace {
bool exists = false;
uint32_t stored = 0;
uint32_t pending = 0;
esp_err_t open_error = ESP_OK;
esp_err_t read_error = ESP_OK;
esp_err_t write_error = ESP_OK;
esp_err_t commit_error = ESP_OK;
}

esp_err_t nvs_open(const char *name, nvs_open_mode_t mode, nvs_handle_t *handle)
{
    assert(std::strcmp(name, "oled") == 0 && mode == NVS_READWRITE);
    *handle = 1;
    return open_error;
}
esp_err_t nvs_get_u32(nvs_handle_t, const char *key, uint32_t *value)
{
    assert(std::strcmp(key, "timeout_s") == 0);
    if (read_error != ESP_OK) return read_error;
    if (!exists) return ESP_ERR_NVS_NOT_FOUND;
    *value = stored;
    return ESP_OK;
}
esp_err_t nvs_set_u32(nvs_handle_t, const char *key, uint32_t value)
{
    assert(std::strcmp(key, "timeout_s") == 0);
    pending = value;
    return write_error;
}
esp_err_t nvs_commit(nvs_handle_t)
{
    if (commit_error != ESP_OK) return commit_error;
    stored = pending;
    exists = true;
    return ESP_OK;
}
void nvs_close(nvs_handle_t) {}

int main()
{
    uint32_t seconds = 99;
    assert(oled::get_timeout(seconds) == ESP_ERR_INVALID_STATE);
    commit_error = ESP_FAIL;
    assert(oled::initialize_settings() == ESP_FAIL);
    assert(oled::get_timeout(seconds) == ESP_ERR_INVALID_STATE && !exists);
    commit_error = ESP_OK;
    assert(oled::initialize_settings() == ESP_OK);
    assert(exists && stored == 300);
    assert(oled::get_timeout(seconds) == ESP_OK && seconds == 300);
    assert(oled::set_timeout(42) == ESP_OK && stored == 42);
    assert(oled::initialize_settings() == ESP_OK);
    assert(oled::get_timeout(seconds) == ESP_OK && seconds == 42);
    assert(oled::set_timeout(0) == ESP_OK && stored == 0);
    assert(oled::initialize_settings() == ESP_OK);
    assert(oled::get_timeout(seconds) == ESP_OK && seconds == 0);
    assert(oled::set_timeout(oled::max_timeout_seconds + 1) == ESP_ERR_INVALID_ARG);
    assert(oled::get_timeout(seconds) == ESP_OK && seconds == 0);
    commit_error = ESP_FAIL;
    assert(oled::set_timeout(10) == ESP_FAIL);
    assert(oled::get_timeout(seconds) == ESP_OK && seconds == 0);
    commit_error = ESP_OK;
    read_error = ESP_FAIL;
    assert(oled::initialize_settings() == ESP_FAIL);
    assert(oled::get_timeout(seconds) == ESP_ERR_INVALID_STATE);
    read_error = ESP_OK;
    stored = oled::max_timeout_seconds + 1;
    assert(oled::initialize_settings() == ESP_ERR_INVALID_ARG);
    assert(oled::get_timeout(seconds) == ESP_ERR_INVALID_STATE);
    open_error = ESP_FAIL;
    assert(oled::initialize_settings() == ESP_FAIL);
    assert(oled::set_timeout(300) == ESP_FAIL);
    open_error = ESP_OK;
    assert(oled::set_timeout(300) == ESP_OK);
    assert(oled::get_timeout(seconds) == ESP_OK && seconds == 300);
}

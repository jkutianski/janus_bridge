#include "storage_startup.h"

#include <esp_log.h>
#include <nvs.h>
#include <nvs_flash.h>

namespace bridge::storage {
namespace {

constexpr char kTag[] = "tuya-matter";

}

esp_err_t initialize()
{
    esp_err_t err = nvs_flash_init();
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Main NVS initialization failed: %s; data preserved", esp_err_to_name(err));
        return err;
    }

    err = nvs_flash_init_partition("fctry");
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Factory NVS initialization failed: %s; data preserved", esp_err_to_name(err));
        return err;
    }

    nvs_handle_t handle;
    err = nvs_open_from_partition("fctry", "chip-factory", NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Factory NVS unavailable: %s", esp_err_to_name(err));
        return err;
    }

    err = nvs_set_str(handle, "vendor-name", "BaldPower");
    if (err == ESP_OK) err = nvs_set_str(handle, "product-name", "Janus Bridge");
    if (err == ESP_OK) err = nvs_set_str(handle, "product-label", "Janus Bridge");
    if (err == ESP_OK) err = nvs_set_u32(handle, "vendor-id", 0xFFF1);
    if (err == ESP_OK) err = nvs_set_u32(handle, "product-id", 0x8001);
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);

    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Matter identity initialization failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(kTag, "Matter identity: BaldPower / Janus Bridge");
    return ESP_OK;
}

}

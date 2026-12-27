#pragma once
#include <cstddef>
#include <cstdint>
#include <esp_err.h>
#include <esp_bootloader_desc.h>
constexpr unsigned ESP_PARTITION_SUBTYPE_APP_FACTORY = 0;
struct esp_partition_t { uint32_t address; size_t size; unsigned subtype; };
enum esp_ota_img_states_t { ESP_OTA_IMG_VALID, ESP_OTA_IMG_PENDING_VERIFY };
using esp_ota_handle_t = unsigned;
constexpr size_t OTA_WITH_SEQUENTIAL_WRITES = 0xfffffffe;
esp_err_t esp_ota_get_bootloader_description(const esp_partition_t *, esp_bootloader_desc_t *);
const esp_partition_t *esp_ota_get_running_partition();
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *);
esp_err_t esp_ota_get_state_partition(const esp_partition_t *, esp_ota_img_states_t *);
esp_err_t esp_ota_begin(const esp_partition_t *, size_t, esp_ota_handle_t *);
esp_err_t esp_ota_write(esp_ota_handle_t, const void *, size_t);
esp_err_t esp_ota_end(esp_ota_handle_t);
esp_err_t esp_ota_abort(esp_ota_handle_t);
esp_err_t esp_ota_set_boot_partition(const esp_partition_t *);
esp_err_t esp_ota_mark_app_valid_cancel_rollback();
esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot();

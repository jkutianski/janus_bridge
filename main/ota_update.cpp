#include "ota_update.h"
#include "status_led.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>

#include <esp_app_desc.h>
#include <esp_bootloader_desc.h>
#include <esp_image_format.h>
#include <esp_log.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#if !CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
#error "OTA requires bootloader rollback support"
#endif

#ifdef _MSC_VER
#define OTA_MARKER_SECTION
#else
#define OTA_MARKER_SECTION __attribute__((section(".rodata_custom_desc"), used))
#endif
extern "C" const uint8_t bridge_ota_image_marker[16] OTA_MARKER_SECTION = {
        'J', 'A', 'N', 'U', 'S', '-', 'O', 'T', 'A', '-', 'V', '1', 0, 0, 0, 0
    };

namespace bridge::ota {
namespace {

constexpr char kTag[] = "bridge-ota";
constexpr uint32_t kRollbackBootloaderVersion = 2;
constexpr size_t kPrefixSize = sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) +
                               sizeof(esp_app_desc_t) + sizeof(bridge_ota_image_marker);
constexpr TickType_t kValidationTimeout = pdMS_TO_TICKS(120000);
std::mutex validation_mutex;
TaskHandle_t validation_task_handle = nullptr;

void reject_pending_image()
{
    ESP_LOGE(kTag, "OTA validation failed; attempting rollback");
    const esp_err_t err = esp_ota_mark_app_invalid_rollback_and_reboot();
    ESP_LOGE(kTag, "Unable to roll back pending image: %s", esp_err_to_name(err));
}

void validation_task(void *)
{
    uint32_t outcome = 0;
    const bool notified = xTaskNotifyWait(0, UINT32_MAX, &outcome, kValidationTimeout) == pdTRUE;
    {
        std::lock_guard<std::mutex> lock(validation_mutex);
        validation_task_handle = nullptr;
    }
    if (notified && outcome == 1) {
        const esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
        if (err == ESP_OK) {
            ESP_LOGI(kTag, "OTA image confirmed after bridge initialization");
        } else {
            ESP_LOGE(kTag, "Unable to confirm OTA image: %s", esp_err_to_name(err));
            reject_pending_image();
        }
    } else {
        reject_pending_image();
    }
    vTaskDelete(nullptr);
}

esp_err_t send_error(httpd_req_t *request, const char *status, const char *body)
{
    httpd_resp_set_status(request, status);
    httpd_resp_set_type(request, "application/json");
    httpd_resp_sendstr(request, body);
    return ESP_FAIL;
}

void abort_update(esp_ota_handle_t handle)
{
    const esp_err_t err = esp_ota_abort(handle);
    if (err != ESP_OK) ESP_LOGE(kTag, "Unable to abort OTA: %s", esp_err_to_name(err));
}

const char *availability(const esp_partition_t *&target)
{
    esp_bootloader_desc_t bootloader{};
    const esp_err_t boot_err = esp_ota_get_bootloader_description(nullptr, &bootloader);
    if (boot_err != ESP_OK) {
        ESP_LOGE(kTag, "Cannot inspect bootloader: %s", esp_err_to_name(boot_err));
        return "bootloader_unavailable";
    }
    if (bootloader.version != kRollbackBootloaderVersion) {
        ESP_LOGW(kTag, "Rollback-capable bootloader is not installed");
        return "bootloader_update_required";
    }
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (!running) return "running_partition_unavailable";
    esp_ota_img_states_t state;
    const esp_err_t state_err = esp_ota_get_state_partition(running, &state);
    if (state_err == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY) {
        return "validation_pending";
    }
    if (state_err != ESP_OK &&
        !(running->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY &&
          state_err == ESP_ERR_NOT_SUPPORTED)) {
        ESP_LOGE(kTag, "Cannot inspect running image state: %s", esp_err_to_name(state_err));
        return "image_state_unavailable";
    }
    target = esp_ota_get_next_update_partition(running);
    if (!target || target->address == running->address) return "no_update_partition";
    return nullptr;
}

bool valid_prefix(const uint8_t *prefix)
{
    esp_image_header_t image{};
    esp_image_segment_header_t segment{};
    esp_app_desc_t app{};
    std::memcpy(&image, prefix, sizeof(image));
    std::memcpy(&segment, prefix + sizeof(image), sizeof(segment));
    std::memcpy(&app, prefix + sizeof(image) + sizeof(segment), sizeof(app));
    const esp_app_desc_t *running = esp_app_get_description();
    return image.magic == ESP_IMAGE_HEADER_MAGIC &&
           segment.data_len >= sizeof(app) + sizeof(bridge_ota_image_marker) &&
           app.magic_word == ESP_APP_DESC_MAGIC_WORD && running &&
           std::memchr(app.project_name, '\0', sizeof(app.project_name)) &&
           std::strncmp(app.project_name, running->project_name, sizeof(app.project_name)) == 0 &&
           std::memcmp(prefix + sizeof(image) + sizeof(segment) + sizeof(app),
                       bridge_ota_image_marker, sizeof(bridge_ota_image_marker)) == 0;
}

} // namespace

esp_err_t start_validation(bool &pending)
{
    pending = false;
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (!running) return ESP_ERR_NOT_FOUND;
    esp_ota_img_states_t state;
    const esp_err_t err = esp_ota_get_state_partition(running, &state);
    if (running->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY &&
        err == ESP_ERR_NOT_SUPPORTED) return ESP_OK;
    if (err != ESP_OK) return err;
    if (state != ESP_OTA_IMG_PENDING_VERIFY) return ESP_OK;
    pending = true;
    if (xTaskCreate(validation_task, "ota-validation", 4096, nullptr, 5,
                    &validation_task_handle) != pdPASS) {
        ESP_LOGE(kTag, "Unable to create OTA validation task");
        reject_pending_image();
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void finish_validation(bool success)
{
    std::lock_guard<std::mutex> lock(validation_mutex);
    if (validation_task_handle &&
        xTaskNotify(validation_task_handle, success ? 1 : 2, eSetValueWithOverwrite) != pdPASS) {
        ESP_LOGE(kTag, "Unable to notify OTA validation task");
    }
}

esp_err_t status(httpd_req_t *request)
{
    const esp_partition_t *target = nullptr;
    const char *error = availability(target);
    if (error) {
        char body[96];
        std::snprintf(body, sizeof(body), "{\"error\":\"%s\"}", error);
        return send_error(request, "503 Service Unavailable", body);
    }
    char body[96];
    std::snprintf(body, sizeof(body), "{\"maxBytes\":%lu}",
                  static_cast<unsigned long>(target->size));
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_sendstr(request, body);
}

esp_err_t upload(httpd_req_t *request)
{
    const esp_partition_t *target = nullptr;
    const char *error = availability(target);
    if (error) {
        char body[96];
        std::snprintf(body, sizeof(body), "{\"error\":\"%s\"}", error);
        return send_error(request, "503 Service Unavailable", body);
    }
    char content_type[32]{};
    if (httpd_req_get_hdr_value_str(request, "Content-Type", content_type, sizeof(content_type)) != ESP_OK ||
        std::strcmp(content_type, "application/octet-stream") != 0 ||
        request->content_len < kPrefixSize || request->content_len > target->size) {
        return send_error(request, "400 Bad Request", "{\"error\":\"invalid_size_or_type\"}");
    }

    struct UpdateIndicator {
        UpdateIndicator() { led::set_updating(true); }
        ~UpdateIndicator() { led::set_updating(false); }
    } indicator;
    uint8_t prefix[kPrefixSize]{};
    size_t received = 0;
    while (received < sizeof(prefix)) {
        const int n = httpd_req_recv(request, reinterpret_cast<char *>(prefix) + received,
                                     sizeof(prefix) - received);
        if (n <= 0) return send_error(request, "400 Bad Request", "{\"error\":\"upload_interrupted\"}");
        received += static_cast<size_t>(n);
    }
    if (!valid_prefix(prefix)) {
        return send_error(request, "400 Bad Request", "{\"error\":\"incompatible_image\"}");
    }

    esp_ota_handle_t handle;
    esp_err_t err = esp_ota_begin(target, OTA_WITH_SEQUENTIAL_WRITES, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Unable to start OTA: %s", esp_err_to_name(err));
        return send_error(request, "500 Internal Server Error", "{\"error\":\"ota_begin_failed\"}");
    }
    err = esp_ota_write(handle, prefix, sizeof(prefix));
    uint8_t buffer[4096];
    while (err == ESP_OK && received < request->content_len) {
        const size_t remaining = request->content_len - received;
        const int n = httpd_req_recv(request, reinterpret_cast<char *>(buffer),
                                     std::min(sizeof(buffer), remaining));
        if (n <= 0) {
            abort_update(handle);
            return send_error(request, "400 Bad Request", "{\"error\":\"upload_interrupted\"}");
        }
        err = esp_ota_write(handle, buffer, static_cast<size_t>(n));
        received += static_cast<size_t>(n);
    }
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Unable to write OTA image: %s", esp_err_to_name(err));
        abort_update(handle);
        return send_error(request, "500 Internal Server Error", "{\"error\":\"ota_write_failed\"}");
    }
    err = esp_ota_end(handle);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "OTA image validation failed: %s", esp_err_to_name(err));
        return send_error(request, "400 Bad Request", "{\"error\":\"invalid_image\"}");
    }
    err = esp_ota_set_boot_partition(target);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Unable to select OTA image: %s", esp_err_to_name(err));
        return send_error(request, "500 Internal Server Error", "{\"error\":\"ota_select_failed\"}");
    }
    httpd_resp_set_type(request, "application/json");
    err = httpd_resp_sendstr(request, "{\"ok\":true,\"restarting\":true}");
    if (err != ESP_OK) ESP_LOGW(kTag, "OTA response was not delivered: %s", esp_err_to_name(err));
    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_restart();
    return ESP_OK;
}

} // namespace bridge::ota

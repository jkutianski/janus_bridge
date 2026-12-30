#include "ota_update.h"
#include "matter_endpoint_restore.h"
#include "status_led.h"
#include <algorithm>
#include <cassert>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <vector>
#include <esp_app_desc.h>
#include <esp_image_format.h>
#include <esp_ota_ops.h>
#include <freertos/task.h>

namespace {
esp_partition_t running{0x50000, 0x530000, ESP_PARTITION_SUBTYPE_APP_FACTORY};
esp_partition_t target{0x580000, 0x530000, 0x10};
esp_app_desc_t app{};
unsigned bootloader_version = 2;
esp_ota_img_states_t image_state = ESP_OTA_IMG_VALID;
esp_err_t state_error = ESP_OK;
bool fail_begin = false;
bool fail_write = false;
bool fail_end = false;
bool fail_select = false;
bool fail_confirm = false;
bool rebooted = false;
bool led_updating = false;
unsigned led_starts = 0;
int begin_count = 0;
int abort_count = 0;
int selected_count = 0;
int confirmed_count = 0;
int rollback_count = 0;
size_t read_limit = std::numeric_limits<size_t>::max();
std::vector<uint8_t> written;
TaskFunction_t worker = nullptr;
unsigned notification = 0;

template<typename T>
void append(std::string &body, const T &object)
{
    body.append(reinterpret_cast<const char *>(&object), sizeof(object));
}

std::string firmware()
{
    esp_image_header_t header{};
    header.magic = ESP_IMAGE_HEADER_MAGIC;
    esp_image_segment_header_t segment{};
    segment.data_len = sizeof(esp_app_desc_t) + 16;
    esp_app_desc_t description{};
    description.magic_word = ESP_APP_DESC_MAGIC_WORD;
    std::strcpy(description.project_name, "bridge_tuya_matter");
    const uint8_t marker[16] = {'J','A','N','U','S','-','O','T','A','-','V','1',0,0,0,0};
    std::string body;
    append(body, header);
    append(body, segment);
    append(body, description);
    body.append(reinterpret_cast<const char *>(marker), sizeof(marker));
    body.append(5000, 'x');
    return body;
}

httpd_req_t request(const std::string &body)
{
    httpd_req_t req;
    req.method = HTTP_POST;
    req.input = body;
    req.content_len = body.size();
    req.headers["Content-Type"] = "application/octet-stream";
    return req;
}

void reset_update()
{
    fail_begin = fail_write = fail_end = fail_select = rebooted = false;
    begin_count = abort_count = selected_count = 0;
    read_limit = std::numeric_limits<size_t>::max();
    written.clear();
}
}

void bridge::led::set_updating(bool value)
{
    led_updating = value;
    if (value) ++led_starts;
}

const char *esp_err_to_name(esp_err_t) { return "test error"; }
const esp_app_desc_t *esp_app_get_description() { return &app; }
esp_err_t esp_ota_get_bootloader_description(const esp_partition_t *, esp_bootloader_desc_t *desc)
{
    desc->version = bootloader_version;
    return ESP_OK;
}
const esp_partition_t *esp_ota_get_running_partition() { return &running; }
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *) { return &target; }
esp_err_t esp_ota_get_state_partition(const esp_partition_t *, esp_ota_img_states_t *state)
{
    *state = image_state;
    return state_error;
}
esp_err_t esp_ota_begin(const esp_partition_t *partition, size_t size, esp_ota_handle_t *handle)
{
    assert(led_updating);
    assert(partition == &target);
    assert(size == OTA_WITH_SEQUENTIAL_WRITES);
    ++begin_count;
    *handle = 1;
    return fail_begin ? ESP_FAIL : ESP_OK;
}
esp_err_t esp_ota_write(esp_ota_handle_t, const void *data, size_t size)
{
    if (fail_write) return ESP_FAIL;
    const auto *bytes = static_cast<const uint8_t *>(data);
    written.insert(written.end(), bytes, bytes + size);
    return ESP_OK;
}
esp_err_t esp_ota_end(esp_ota_handle_t) { return fail_end ? ESP_FAIL : ESP_OK; }
esp_err_t esp_ota_abort(esp_ota_handle_t) { ++abort_count; return ESP_OK; }
esp_err_t esp_ota_set_boot_partition(const esp_partition_t *partition)
{
    assert(partition == &target);
    ++selected_count;
    return fail_select ? ESP_FAIL : ESP_OK;
}
esp_err_t esp_ota_mark_app_valid_cancel_rollback()
{
    ++confirmed_count;
    return fail_confirm ? ESP_FAIL : ESP_OK;
}
esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot() { ++rollback_count; return ESP_OK; }
void esp_restart() { assert(led_updating); rebooted = true; }
void vTaskDelay(TickType_t) {}
void vTaskDelete(void *) {}
BaseType_t xTaskCreate(TaskFunction_t fn, const char *, unsigned, void *, unsigned, void *handle)
{
    worker = fn;
    *static_cast<TaskHandle_t *>(handle) = reinterpret_cast<TaskHandle_t>(1);
    return pdPASS;
}
BaseType_t xTaskNotify(TaskHandle_t, unsigned value, eNotifyAction)
{
    notification = value;
    return pdPASS;
}
BaseType_t xTaskNotifyWait(unsigned, unsigned, unsigned *value, TickType_t)
{
    *value = notification;
    return notification ? pdTRUE : 0;
}
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *req, const char *name, char *out, size_t size)
{
    const auto it = req->headers.find(name);
    if (it == req->headers.end() || it->second.size() + 1 > size) return ESP_FAIL;
    std::memcpy(out, it->second.c_str(), it->second.size() + 1);
    return ESP_OK;
}
int httpd_req_recv(httpd_req_t *req, char *buffer, size_t size)
{
    const size_t limit = std::min(req->input.size(), read_limit);
    if (req->input_offset >= limit) return 0;
    const size_t count = std::min({size, limit - req->input_offset, size_t{137}});
    std::memcpy(buffer, req->input.data() + req->input_offset, count);
    req->input_offset += count;
    return static_cast<int>(count);
}
esp_err_t httpd_resp_set_status(httpd_req_t *req, const char *status) { req->status = status; return ESP_OK; }
esp_err_t httpd_resp_set_type(httpd_req_t *, const char *) { return ESP_OK; }
esp_err_t httpd_resp_sendstr(httpd_req_t *req, const char *text) { req->output = text; return ESP_OK; }

int main(int argc, char **argv)
{
    using namespace bridge::ota;
    std::strcpy(app.project_name, "bridge_tuya_matter");
    const std::string image = firmware();

    bootloader_version = 1;
    httpd_req_t unavailable;
    assert(status(&unavailable) == ESP_FAIL);
    assert(unavailable.output.find("bootloader_update_required") != std::string::npos);
    auto blocked = request(image);
    assert(upload(&blocked) == ESP_FAIL && begin_count == 0);
    bootloader_version = 2;
    httpd_req_t ready;
    assert(status(&ready) == ESP_OK);
    assert(ready.output == "{\"maxBytes\":5439488}");

    auto invalid_type = request(image);
    invalid_type.headers["Content-Type"] = "text/plain";
    assert(upload(&invalid_type) == ESP_FAIL && begin_count == 0);
    assert(led_starts == 0 && !led_updating);
    auto too_large = request(image);
    too_large.content_len = target.size + 1;
    assert(upload(&too_large) == ESP_FAIL && begin_count == 0);
    auto invalid_image = request(image);
    invalid_image.input[288] = 'X';
    assert(upload(&invalid_image) == ESP_FAIL && begin_count == 0);
    assert(led_starts == 1 && !led_updating);
    auto other_project = request(image);
    other_project.input[sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) +
                        offsetof(esp_app_desc_t, project_name)] = 'X';
    assert(upload(&other_project) == ESP_FAIL && begin_count == 0);

    fail_begin = true;
    auto cannot_begin = request(image);
    assert(upload(&cannot_begin) == ESP_FAIL && selected_count == 0);
    assert(!led_updating);
    reset_update();
    fail_write = true;
    auto cannot_write = request(image);
    assert(upload(&cannot_write) == ESP_FAIL && abort_count == 1 && selected_count == 0);
    reset_update();
    read_limit = 350;
    auto interrupted = request(image);
    assert(upload(&interrupted) == ESP_FAIL && abort_count == 1 && selected_count == 0);
    assert(!led_updating);
    reset_update();
    fail_end = true;
    auto invalid_end = request(image);
    assert(upload(&invalid_end) == ESP_FAIL && selected_count == 0 && !rebooted);
    reset_update();
    fail_select = true;
    auto cannot_select = request(image);
    assert(upload(&cannot_select) == ESP_FAIL && selected_count == 1 && !rebooted);
    reset_update();
    auto good = request(image);
    assert(upload(&good) == ESP_OK);
    assert(selected_count == 1 && rebooted);
    assert(!led_updating);
    assert(good.output == "{\"ok\":true,\"restarting\":true}");
    assert(std::string(written.begin(), written.end()) == image);

    if (argc == 2) {
        std::ifstream file(argv[1], std::ios::binary);
        assert(file);
        const std::string built_image{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
        reset_update();
        auto built = request(built_image);
        assert(upload(&built) == ESP_OK);
        assert(selected_count == 1 && rebooted);
        assert(std::string(written.begin(), written.end()) == built_image);
    }

    state_error = ESP_ERR_NOT_SUPPORTED;
    bool pending = true;
    assert(start_validation(pending) == ESP_OK && !pending);
    running.subtype = 0x10;
    assert(start_validation(pending) == ESP_ERR_NOT_SUPPORTED);
    httpd_req_t unknown_state;
    assert(status(&unknown_state) == ESP_FAIL);
    assert(unknown_state.output.find("image_state_unavailable") != std::string::npos);
    state_error = ESP_OK;
    image_state = ESP_OTA_IMG_PENDING_VERIFY;
    unsigned restored = 0;
    const auto restore = [&](uint16_t device) {
        ++restored;
        return device == 1 ? ESP_FAIL : ESP_OK;
    };
    assert(bridge::restore_matter_endpoints(3, false, restore) == ESP_OK);
    assert(restored == 3);
    restored = 0;
    assert(bridge::restore_matter_endpoints(3, true, restore) == ESP_FAIL);
    assert(restored == 3);
    restored = 0;
    assert(bridge::restore_matter_endpoints(3, true, [&](uint16_t) {
        ++restored;
        return ESP_OK;
    }) == ESP_OK);
    assert(restored == 3);
    assert(bridge::restore_matter_endpoints(0, true, restore) == ESP_OK);
    assert(bridge::restore_matter_endpoints(3, true, [](uint16_t device) {
        return device == 0 ? ESP_ERR_INVALID_STATE :
               device == 2 ? ESP_FAIL : ESP_OK;
    }) == ESP_ERR_INVALID_STATE);

    pending = false;
    assert(start_validation(pending) == ESP_OK && pending && worker);
    const esp_err_t restored_ok = bridge::restore_matter_endpoints(
        3, pending, [](uint16_t) { return ESP_OK; });
    finish_validation(restored_ok == ESP_OK);
    worker(nullptr);
    assert(confirmed_count == 1 && rollback_count == 0);
    notification = 0;
    assert(start_validation(pending) == ESP_OK && pending);
    const esp_err_t endpoint_error =
        bridge::restore_matter_endpoints(3, pending, restore);
    finish_validation(endpoint_error == ESP_OK);
    worker(nullptr);
    assert(confirmed_count == 1 && rollback_count == 1);
    notification = 0;
    assert(start_validation(pending) == ESP_OK && pending);
    worker(nullptr);
    assert(rollback_count == 2);
    notification = 0;
    fail_confirm = true;
    assert(start_validation(pending) == ESP_OK && pending);
    finish_validation(true);
    worker(nullptr);
    assert(rollback_count == 3);
}

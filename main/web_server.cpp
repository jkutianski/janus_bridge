#include "web_server.h"
#include "web_tls.h"
#include "matter_service.h"
#include "recent_error.h"
#include "web_auth.h"
#include "ota_update.h"
#include "oled_settings.h"
#include "status_led.h"
#include "bridge_reset.h"
#include "dp_ids.h"
#include "web_assets.h"

#include <cstdio>
#include <cstring>
#include <vector>

#include <cJSON.h>
#include <esp_app_desc.h>
#include <esp_heap_caps.h>
#include <esp_flash.h>
#include <esp_image_format.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_http_server.h>
#include <esp_log.h>
#include <esp_system.h>
#include <esp_netif.h>
#include <esp_wifi.h>
#include <esp_mac.h>
#include <esp_timer.h>
#include <esp_log_write.h>
#include <mbedtls/platform_util.h>
#include <nvs.h>
#include <cstdarg>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "tuya_bridge.h"

extern const uint8_t index_html_start[] asm("_binary_index_html_start");
extern const uint8_t index_html_end[] asm("_binary_index_html_end");
extern const uint8_t favicon_svg_start[] asm("_binary_favicon_svg_start");
extern const uint8_t favicon_svg_end[] asm("_binary_favicon_svg_end");
extern const uint8_t styles_css_start[] asm("_binary_styles_css_start");
extern const uint8_t styles_css_end[] asm("_binary_styles_css_end");
extern const uint8_t app_js_start[] asm("_binary_app_js_start");
extern const uint8_t app_js_end[] asm("_binary_app_js_end");
extern const uint8_t qrcode_min_js_start[] asm("_binary_qrcode_min_js_start");
extern const uint8_t qrcode_min_js_end[] asm("_binary_qrcode_min_js_end");
extern const uint8_t index_html_gz_start[] asm("_binary_index_html_gz_start");
extern const uint8_t index_html_gz_end[] asm("_binary_index_html_gz_end");
extern const uint8_t favicon_svg_gz_start[] asm("_binary_favicon_svg_gz_start");
extern const uint8_t favicon_svg_gz_end[] asm("_binary_favicon_svg_gz_end");
extern const uint8_t styles_css_gz_start[] asm("_binary_styles_css_gz_start");
extern const uint8_t styles_css_gz_end[] asm("_binary_styles_css_gz_end");
extern const uint8_t app_js_gz_start[] asm("_binary_app_js_gz_start");
extern const uint8_t app_js_gz_end[] asm("_binary_app_js_gz_end");
extern const uint8_t qrcode_min_js_gz_start[] asm("_binary_qrcode_min_js_gz_start");
extern const uint8_t qrcode_min_js_gz_end[] asm("_binary_qrcode_min_js_gz_end");
extern const uint8_t mapping_rules_json_start[] asm("_binary_mapping_rules_json_start");

namespace {

constexpr char kTag[] = "tuya-web";
constexpr size_t kMaxUriHandlers = 38;
constexpr size_t kLiveLogLines = 64;
constexpr size_t kLiveLogLineSize = 512;

struct live_log_entry_t {
    char text[kLiveLogLineSize];
};

static live_log_entry_t s_live_logs[kLiveLogLines];
static size_t s_live_log_next = 0;
static size_t s_live_log_count = 0;
static vprintf_like_t s_original_log_vprintf = nullptr;

struct DebugGroup {
    const char *name;
    const char *const *tags;
    esp_log_level_t *previous_levels;
    size_t count;
    bool enabled;
    bool valid;
};

static const char *const kBridgeDebugTags[] = {
    "tuya-matter", "bridge-matter", "bridge-oled", "bridge-ota", "oled-settings",
    "led-settings", "status-led", "tuya-web", "web-auth", "tuya-web-tls",
    "bridge-diagnostics"
};
static const char *const kTuyaDebugTags[] = {"tuya-bridge"};
static esp_log_level_t s_bridge_previous_levels[sizeof(kBridgeDebugTags) / sizeof(kBridgeDebugTags[0])];
static esp_log_level_t s_tuya_previous_levels[sizeof(kTuyaDebugTags) / sizeof(kTuyaDebugTags[0])];
static DebugGroup s_debug_groups[] = {
    {"bridge", kBridgeDebugTags, s_bridge_previous_levels, sizeof(kBridgeDebugTags) / sizeof(kBridgeDebugTags[0]), false, true},
    {"tuya", kTuyaDebugTags, s_tuya_previous_levels, sizeof(kTuyaDebugTags) / sizeof(kTuyaDebugTags[0]), false, true},
};

static void live_log_add(const char *text)
{
    if (!text || text[0] == '\0') {
        return;
    }

    char *dst = s_live_logs[s_live_log_next].text;
    size_t length = strnlen(text, kLiveLogLineSize - 1);
    while (length > 0 &&
           (text[length - 1] == '\r' || text[length - 1] == '\n')) {
        --length;
    }
    memcpy(dst, text, length);
    dst[length] = '\0';
    s_live_log_next = (s_live_log_next + 1) % kLiveLogLines;
    if (s_live_log_count < kLiveLogLines) {
        ++s_live_log_count;
    }
}

static int live_log_vprintf(const char *format, va_list args)
{
    char line[kLiveLogLineSize]{};
    va_list original_args;
    va_copy(original_args, args);
    int result = vsnprintf(line, sizeof(line), format, args);
    if (s_original_log_vprintf) {
        s_original_log_vprintf(format, original_args);
    }
    va_end(original_args);
    live_log_add(line);
    return result;
}

esp_err_t send_json(httpd_req_t *request, cJSON *root, const char *error_message)
{
    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json) {
        ESP_LOGE(kTag, "%s", error_message);
        httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, error_message);
        return ESP_FAIL;
    }
    httpd_resp_set_type(request, "application/json");
    esp_err_t err = httpd_resp_sendstr(request, json);
    cJSON_free(json);
    return err;
}

esp_err_t root_handler(httpd_req_t *request)
{
    return send_embedded_asset(request, index_html_start, index_html_end, "text/html", false,
                               index_html_gz_start, index_html_gz_end);
}

esp_err_t favicon_handler(httpd_req_t *request)
{
    return send_embedded_asset(request, favicon_svg_start, favicon_svg_end, "image/svg+xml", true,
                               favicon_svg_gz_start, favicon_svg_gz_end);
}

esp_err_t styles_handler(httpd_req_t *request)
{
    return send_embedded_asset(request, styles_css_start, styles_css_end, "text/css", true,
                               styles_css_gz_start, styles_css_gz_end);
}

esp_err_t javascript_handler(httpd_req_t *request)
{
    return send_embedded_asset(request, app_js_start, app_js_end, "application/javascript", true,
                               app_js_gz_start, app_js_gz_end);
}

esp_err_t qrcode_handler(httpd_req_t *request)
{
    return send_embedded_asset(request, qrcode_min_js_start, qrcode_min_js_end,
                               "application/javascript", true,
                               qrcode_min_js_gz_start, qrcode_min_js_gz_end);
}

esp_err_t reboot_post_handler(httpd_req_t *request)
{
    httpd_resp_set_type(request, "application/json");
    const esp_err_t err = httpd_resp_sendstr(request, "{\"ok\":true}");
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Unable to send reboot response: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(kTag, "Reboot requested from web interface");
    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_restart();
    return ESP_OK;
}

esp_err_t reset_nvs_post_handler(httpd_req_t *request)
{
    httpd_resp_set_type(request, "application/json");
    const esp_err_t err = httpd_resp_sendstr(request, "{\"ok\":true}");
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Unable to send factory reset response: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGW(kTag, "Factory reset requested from web interface");
    vTaskDelay(pdMS_TO_TICKS(1000));
    bridge_factory_reset();
    return ESP_OK;
}

esp_err_t devices_get_handler(httpd_req_t *request)
{
    cJSON *root = cJSON_CreateObject();
    cJSON *items = cJSON_AddArrayToObject(root, "devices");

    for (uint16_t i = 0; i < TUYA_DEVICE_COUNT; ++i) {
        tuya_device_snapshot device{};
        if (tuya_bridge_get_device(i, device) != ESP_OK) {
            cJSON_Delete(root);
            return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                       "Unable to read device");
        }
        if (device.dev_id[0] == '\0') {
            continue;
        }

        cJSON *item = cJSON_CreateObject();
        cJSON_AddNumberToObject(item, "index", i);
        cJSON_AddStringToObject(item, "name",
                                device.name[0] ? device.name : device.dev_id);
        cJSON_AddStringToObject(item, "ip", device.ip);
        cJSON_AddStringToObject(item, "id", device.dev_id);
        cJSON_AddStringToObject(item, "keyMasked", "••••••••••••••••");
        cJSON_AddNumberToObject(item, "connected",
                                tuya_bridge_is_reachable(i) ? 1 : 0);
        cJSON_AddBoolToObject(item, "sessionReady",
                              device.session_ready);
        cJSON_AddStringToObject(item, "lastError",
                                device.last_error);
        tuya_power_state power_state = tuya_bridge_get_power_state(i);
        if (power_state == tuya_power_state::unknown) {
            cJSON_AddNullToObject(item, "powerState");
        } else {
            cJSON_AddBoolToObject(item, "powerState",
                                  power_state == tuya_power_state::on);
        }

        char version[8];
        snprintf(version, sizeof(version), "3.%u",
                 static_cast<unsigned>(static_cast<uint8_t>(device.version) - 30));
        cJSON_AddStringToObject(item, "version", version);

        cJSON *dps = cJSON_AddArrayToObject(item, "dps");
        cJSON *dp_ids_json = cJSON_AddArrayToObject(item, "dpIds");
        uint16_t dp_count = 0;
        for (uint16_t slot = 0; slot < TUYA_DPS_PER_DEVICE; ++slot) {
            cJSON_AddItemToArray(dp_ids_json,
                                 cJSON_CreateNumber(device.dp_id[slot]));
            const uint16_t endpoint_id = device.matter_ep[slot];
            if (endpoint_id != 0) {
                cJSON *dp = cJSON_CreateObject();
                cJSON_AddNumberToObject(dp, "dp", device.dp_id[slot]);
                cJSON_AddNumberToObject(dp, "endpoint",
                                        endpoint_id);
                cJSON_AddItemToArray(dps, dp);
                ++dp_count;
            }
        }
        cJSON_AddNumberToObject(item, "dpCount",
                                device.dp_count > 0 ? device.dp_count : dp_count);
        cJSON_AddStringToObject(item, "type",
                                device.type[0] ? device.type : "onoff");
        if (device.mapping_count) {
            cJSON *mappings = bridge::device_mappings_json(device.mappings, device.mapping_count);
            if (!mappings || !cJSON_AddItemToObject(item, "mappings", mappings)) {
                cJSON_Delete(mappings);
                cJSON_Delete(item);
                cJSON_Delete(root);
                return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                           "Unable to encode device mappings");
            }
            for (uint8_t slot = 0; slot < device.mapping_count; ++slot) {
                const auto &mapping = device.mappings[slot];
                if (mapping.role != bridge::MappingRole::relay_status &&
                    mapping.role != bridge::MappingRole::light_mode) continue;
                const bool relay = mapping.role == bridge::MappingRole::relay_status;
                const char *state = relay ? device.relay_status : device.light_mode;
                cJSON *setting = cJSON_AddObjectToObject(item, relay ? "relayStatus" : "lightMode");
                cJSON *options = setting ? cJSON_AddArrayToObject(setting, "options") : nullptr;
                bool ok = setting && options && cJSON_AddBoolToObject(setting, "command", true) &&
                          (state[0] ? cJSON_AddStringToObject(setting, "value", state)
                                    : cJSON_AddNullToObject(setting, "value"));
                for (unsigned option = 0; ok && option < 3; ++option) {
                    cJSON *value = cJSON_CreateString(mapping.values[option]);
                    if (!value || !cJSON_AddItemToArray(options, value)) {
                        cJSON_Delete(value);
                        ok = false;
                    }
                }
                if (!ok) {
                    cJSON_Delete(item);
                    cJSON_Delete(root);
                    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                               "Unable to encode device settings");
                }
            }
        }
        cJSON_AddItemToArray(items, item);
    }

    cJSON_AddNumberToObject(root, "total", tuya_bridge_device_count());
    cJSON_AddNumberToObject(root, "capacity", TUYA_DEVICE_COUNT);

    return send_json(request, root, "Unable to encode device list");
}

esp_err_t devices_export_handler(httpd_req_t *request)
{
    cJSON *items = cJSON_CreateArray();
    if (!items) {
        cJSON_Delete(items);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Unable to export devices");
    }

    for (uint16_t i = 0; i < TUYA_DEVICE_COUNT; ++i) {
        tuya_device_snapshot device{};
        if (tuya_bridge_get_device(i, device) != ESP_OK) {
            cJSON_Delete(items);
            return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                       "Unable to read device for export");
        }
        if (!device.dev_id[0]) continue;
        const uint8_t version = static_cast<uint8_t>(device.version);
        if (strlen(device.local_key) != 16 || !device.ip[0] ||
            device.dp_count == 0 || device.dp_count > TUYA_DPS_PER_DEVICE ||
            version < 33 || version > 35) {
            cJSON_Delete(items);
            return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                       "Device configuration cannot be exported");
        }
        char version_text[8];
        snprintf(version_text, sizeof(version_text), "3.%u", static_cast<unsigned>(version - 30));
        cJSON *item = cJSON_CreateObject();
        cJSON *metadata = item ? cJSON_AddObjectToObject(item, "janus") : nullptr;
        cJSON *dps = metadata ? cJSON_AddArrayToObject(metadata, "dpIds") : nullptr;
        if (!item || !metadata || !dps ||
            !cJSON_AddStringToObject(item, "id", device.dev_id) ||
            !cJSON_AddStringToObject(item, "key", device.local_key) ||
            !cJSON_AddStringToObject(item, "name", device.name[0] ? device.name : device.dev_id) ||
            !cJSON_AddStringToObject(item, "ip", device.ip) ||
            !cJSON_AddStringToObject(item, "version", version_text) ||
            !cJSON_AddNumberToObject(metadata, "schemaVersion", 1) ||
            !cJSON_AddStringToObject(metadata, "type", device.type[0] ? device.type : "onoff")) {
            cJSON_Delete(item);
            cJSON_Delete(items);
            return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                       "Unable to encode devices");
        }
        if (device.mapping_count) {
            cJSON *mappings = bridge::device_mappings_json(device.mappings, device.mapping_count);
            if (!mappings || !cJSON_AddItemToObject(metadata, "mappings", mappings)) {
                cJSON_Delete(mappings);
                cJSON_Delete(item);
                cJSON_Delete(items);
                return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                           "Unable to encode device mappings");
            }
        }
        for (uint16_t slot = 0; slot < device.dp_count; ++slot) {
            cJSON *dp = cJSON_CreateNumber(device.dp_id[slot]);
            if (!dp || !cJSON_AddItemToArray(dps, dp)) {
                cJSON_Delete(dp);
                cJSON_Delete(item);
                cJSON_Delete(items);
                return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                           "Unable to encode devices");
            }
        }
        if (!cJSON_AddItemToArray(items, item)) {
            cJSON_Delete(item);
            cJSON_Delete(items);
            return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                       "Unable to encode devices");
        }
    }
    return send_json(request, items, "Unable to encode devices");
}

esp_err_t mapping_rules_get_handler(httpd_req_t *request)
{
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_sendstr(request, reinterpret_cast<const char *>(mapping_rules_json_start));
}

esp_err_t read_request_json(httpd_req_t *request, cJSON **root)
{
    if (request->content_len <= 0 || request->content_len > 2048) {
        httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                            "Invalid JSON body");
        return ESP_ERR_INVALID_SIZE;
    }

    std::vector<char> body(request->content_len + 1, 0);
    int received = 0;
    while (received < request->content_len) {
        int result = httpd_req_recv(request, body.data() + received,
                                    request->content_len - received);
        if (result <= 0) {
            mbedtls_platform_zeroize(body.data(), body.size());
            return ESP_FAIL;
        }
        received += result;
    }

    *root = cJSON_Parse(body.data());
    mbedtls_platform_zeroize(body.data(), body.size());
    if (!*root) {
        httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                            "Malformed JSON");
        return ESP_ERR_INVALID_ARG;
    }
    return ESP_OK;
}

esp_err_t display_get_handler(httpd_req_t *request)
{
    uint32_t seconds;
    if (oled::get_timeout(seconds) != ESP_OK) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                  "OLED settings unavailable");
    }
    cJSON *root = cJSON_CreateObject();
    if (!root || !cJSON_AddNumberToObject(root, "timeoutSeconds", seconds)) {
        cJSON_Delete(root);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                  "Unable to encode OLED settings");
    }
    return send_json(request, root, "Unable to encode OLED settings");
}

esp_err_t display_post_handler(httpd_req_t *request)
{
    cJSON *root = nullptr;
    esp_err_t err = read_request_json(request, &root);
    if (err != ESP_OK) return err;
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(root, "timeoutSeconds");
    if (!cJSON_IsNumber(value) || value->valuedouble < 0 ||
        value->valuedouble > oled::max_timeout_seconds ||
        value->valuedouble != value->valueint) {
        cJSON_Delete(root);
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                  "Invalid OLED timeout");
    }
    const uint32_t seconds = static_cast<uint32_t>(value->valueint);
    cJSON_Delete(root);
    err = oled::set_timeout(seconds);
    if (err != ESP_OK) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                  "Unable to save OLED timeout");
    }
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_sendstr(request, "{\"ok\":true}");
}

esp_err_t led_get_handler(httpd_req_t *request)
{
    bridge::led::Settings settings{};
    if (bridge::led::get_settings(settings) != ESP_OK) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                  "LED settings unavailable");
    }
    cJSON *root = cJSON_CreateObject();
    cJSON *states = root ? cJSON_AddArrayToObject(root, "states") : nullptr;
    if (!root || !states || !cJSON_AddBoolToObject(root, "available", bridge::led::available())) {
        cJSON_Delete(root);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                  "Unable to encode LED settings");
    }
    for (const auto &s : settings.states) {
        cJSON *item = cJSON_CreateObject();
        if (!item || !cJSON_AddNumberToObject(item, "color", s.color) ||
            !cJSON_AddNumberToObject(item, "brightness", s.brightness) ||
            !cJSON_AddNumberToObject(item, "effect", static_cast<unsigned>(s.effect)) ||
            !cJSON_AddItemToArray(states, item)) {
            cJSON_Delete(item);
            cJSON_Delete(root);
            return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                      "Unable to encode LED settings");
        }
    }
    return send_json(request, root, "Unable to encode LED settings");
}

esp_err_t led_post_handler(httpd_req_t *request)
{
    cJSON *root = nullptr;
    esp_err_t err = read_request_json(request, &root);
    if (err != ESP_OK) return err;
    const cJSON *states = cJSON_GetObjectItemCaseSensitive(root, "states");
    bridge::led::Settings settings{};
    bool valid = cJSON_IsArray(states) &&
                 cJSON_GetArraySize(states) == static_cast<int>(bridge::led::state_count);
    for (unsigned i = 0; valid && i < bridge::led::state_count; ++i) {
        const cJSON *item = cJSON_GetArrayItem(states, i);
        const cJSON *color = cJSON_GetObjectItemCaseSensitive(item, "color");
        const cJSON *brightness = cJSON_GetObjectItemCaseSensitive(item, "brightness");
        const cJSON *effect = cJSON_GetObjectItemCaseSensitive(item, "effect");
        valid = cJSON_IsObject(item) && cJSON_IsNumber(color) &&
                color->valuedouble >= 0 && color->valuedouble <= 0xffffff &&
                color->valuedouble == color->valueint && cJSON_IsNumber(brightness) &&
                brightness->valuedouble >= 0 && brightness->valuedouble <= 100 &&
                brightness->valuedouble == brightness->valueint && cJSON_IsNumber(effect) &&
                effect->valuedouble >= 0 && effect->valuedouble <= 3 &&
                effect->valuedouble == effect->valueint;
        if (valid) settings.states[i] = {static_cast<uint32_t>(color->valueint),
                                         static_cast<uint8_t>(brightness->valueint),
                                         static_cast<bridge::led::Effect>(effect->valueint)};
    }
    cJSON_Delete(root);
    if (!valid || !bridge::led::valid_for_save(settings)) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid LED settings");
    }
    err = bridge::led::set_settings(settings);
    if (err != ESP_OK) return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                                  "Unable to save LED settings");
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_sendstr(request, "{\"ok\":true}");
}

esp_err_t send_device_change_error(httpd_req_t *request, DeviceChangeRecovery recovery)
{
    httpd_resp_set_status(request, "500 Internal Server Error");
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_sendstr(
        request, recovery == DeviceChangeRecovery::restored
                     ? "{\"error\":\"device_change_restored\"}"
                 : recovery == DeviceChangeRecovery::uncertain
                     ? "{\"error\":\"device_change_uncertain\"}"
                     : "{\"error\":\"device_restart_required\"}");
}

esp_err_t devices_post_handler(httpd_req_t *request)
{
    cJSON *body = nullptr;
    esp_err_t err = read_request_json(request, &body);
    if (err != ESP_OK) {
        return err;
    }

    cJSON *index = cJSON_GetObjectItem(body, "index");
    cJSON *ip = cJSON_GetObjectItem(body, "ip");
    cJSON *id = cJSON_GetObjectItem(body, "id");
    cJSON *key = cJSON_GetObjectItem(body, "key");
    cJSON *version = cJSON_GetObjectItem(body, "version");
    cJSON *name = cJSON_GetObjectItem(body, "name");
    cJSON *type = cJSON_GetObjectItem(body, "type");
    cJSON *dp_count = cJSON_GetObjectItem(body, "dpCount");
    cJSON *dp_ids_json = cJSON_GetObjectItem(body, "dpIds");
    cJSON *mappings_json = cJSON_GetObjectItemCaseSensitive(body, "mappings");

    if (!ip || !cJSON_IsString(ip) || ip->valuestring[0] == '\0' ||
        !id || !cJSON_IsString(id) || id->valuestring[0] == '\0' ||
        (key && (!cJSON_IsString(key) || (key->valuestring && strlen(key->valuestring) != 0 &&
                                          strlen(key->valuestring) != 16)))) {
        cJSON_Delete(body);
        httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                            "ip, id and a 16-byte key are required");
        return ESP_FAIL;
    }
    if (!valid_device_ipv4(ip->valuestring)) {
        cJSON_Delete(body);
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid IPv4 address");
    }

    tuya_device_snapshot selected{};
    if (strlen(id->valuestring) >= sizeof(selected.dev_id)) {
        cJSON_Delete(body);
        httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                            "Device ID is too long");
        return ESP_FAIL;
    }
    if (name && (!cJSON_IsString(name) || strlen(name->valuestring) >= sizeof(selected.name))) {
        cJSON_Delete(body);
        httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                            "Device name must be at most 31 bytes");
        return ESP_FAIL;
    }

    uint16_t dev_idx = 0xffff;
    if (index && !cJSON_IsNull(index)) {
        if (!cJSON_IsNumber(index) || index->valueint < 0 ||
            index->valueint >= TUYA_DEVICE_COUNT ||
            index->valuedouble != index->valueint) {
            cJSON_Delete(body);
            httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                                "Invalid device index");
            return ESP_FAIL;
        }
        dev_idx = static_cast<uint16_t>(index->valueint);
    }

    uint16_t first_free = 0xffff;
    for (uint16_t i = 0; i < TUYA_DEVICE_COUNT; ++i) {
        tuya_device_snapshot device{};
        if (tuya_bridge_get_device(i, device) != ESP_OK) {
            cJSON_Delete(body);
            return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                       "Unable to read device configuration");
        }
        if (i == dev_idx) selected = device;
        if (!device.dev_id[0] && first_free == 0xffff) first_free = i;
        if (i != dev_idx && device.dev_id[0] != '\0' &&
            strcmp(device.dev_id, id->valuestring) == 0) {
            cJSON_Delete(body);
            httpd_resp_set_status(request, "409 Conflict");
            httpd_resp_set_type(request, "application/json");
            return httpd_resp_sendstr(request, "{\"error\":\"duplicate_device\"}");
        }
    }

    if (dev_idx == 0xffff) {
        dev_idx = first_free;
    }

    if (dev_idx >= TUYA_DEVICE_COUNT) {
        cJSON_Delete(body);
        httpd_resp_set_status(request, "409 Conflict");
        httpd_resp_set_type(request, "application/json");
        return httpd_resp_sendstr(request, "{\"error\":\"capacity\"}");
    }

    const char *local_key = key && cJSON_IsString(key) ? key->valuestring : "";
    if (!local_key[0] && selected.dev_id[0]) {
        local_key = selected.local_key;
    }
    if (strlen(local_key) != 16) {
        cJSON_Delete(body);
        httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                            "A 16-byte key is required for new devices");
        return ESP_FAIL;
    }

    if (cJSON_GetObjectItemCaseSensitive(body, "profile")) {
        cJSON_Delete(body);
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "DP profiles are not supported");
    }

    tuya_protocol_version protocol = tuya_protocol_version::V33;
    if (version && cJSON_IsString(version)) {
        if (strcmp(version->valuestring, "3.4") == 0) {
            protocol = tuya_protocol_version::V34;
        } else if (strcmp(version->valuestring, "3.5") == 0) {
            protocol = tuya_protocol_version::V35;
        }
    }

    uint16_t dps = 0;
    uint16_t dp_ids[TUYA_DPS_PER_DEVICE] = {};
    if (!parse_device_dp_ids(dp_count, dp_ids_json, dp_ids, TUYA_DPS_PER_DEVICE, dps)) {
        cJSON_Delete(body);
        httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid DP count or IDs");
        return ESP_FAIL;
    }
    bridge::DeviceMapping mappings[TUYA_DPS_PER_DEVICE]{};
    uint8_t mapping_count = 0;
    if (mappings_json) {
        if (!bridge::parse_device_mappings(mappings_json, mappings, mapping_count) ||
            mapping_count != dps) {
            cJSON_Delete(body);
            return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid device mappings");
        }
        for (uint8_t slot = 0; slot < mapping_count; ++slot) {
            if (mappings[slot].dp != dp_ids[slot]) {
                cJSON_Delete(body);
                return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Mapping DP IDs do not match");
            }
        }
    } else if (selected.mapping_count) {
        mapping_count = selected.mapping_count;
        memcpy(mappings, selected.mappings, sizeof(mappings));
    }
    DeviceChangeRecovery recovery;
    err = tuya_bridge_set_device(
        dev_idx,
        ip->valuestring,
        id->valuestring,
        local_key,
        protocol,
        name && cJSON_IsString(name) ? name->valuestring : id->valuestring,
        type && cJSON_IsString(type) ? type->valuestring : "onoff",
        dps,
        dp_ids,
        mappings,
        mapping_count,
        recovery);
    cJSON_Delete(body);
    if (err != ESP_OK) {
        if (recovery != DeviceChangeRecovery::none) {
            return send_device_change_error(request, recovery);
        }
        httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                            "Unable to save Tuya device");
        return err;
    }

    httpd_resp_set_type(request, "application/json");
    return httpd_resp_sendstr(request, tuya_bridge_is_reachable(dev_idx)
                                           ? "{\"ok\":true,\"connected\":true}"
                                           : "{\"ok\":true,\"connected\":false}");
}

esp_err_t devices_control_handler(httpd_req_t *request)
{
    cJSON *body = nullptr;
    esp_err_t err = read_request_json(request, &body);
    if (err != ESP_OK) {
        return err;
    }

    constexpr char prefix[] = "/api/devices/";
    if (strncmp(request->uri, prefix, sizeof(prefix) - 1) != 0) {
        cJSON_Delete(body);
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid control URI");
    }
    const char *index_start = request->uri + sizeof(prefix) - 1;
    char *end = nullptr;
    unsigned long dev_idx = strtoul(index_start, &end, 10);
    if (*index_start < '0' || *index_start > '9' || dev_idx >= TUYA_DEVICE_COUNT) {
        cJSON_Delete(body);
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid device index");
    }
    if (strncmp(end, "/settings", sizeof("/settings") - 1) == 0 &&
        (end[sizeof("/settings") - 1] == '\0' || end[sizeof("/settings") - 1] == '?')) {
        const cJSON *setting = cJSON_GetObjectItemCaseSensitive(body, "setting");
        const cJSON *value = cJSON_GetObjectItemCaseSensitive(body, "value");
        const cJSON *device_id = cJSON_GetObjectItemCaseSensitive(body, "id");
        if (!cJSON_IsString(setting) || !cJSON_IsString(value) ||
            !cJSON_IsString(device_id) || !device_id->valuestring[0]) {
            cJSON_Delete(body);
            return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid setting");
        }
        bridge::MappingRole role;
        if (strcmp(setting->valuestring, "relayStatus") == 0) role = bridge::MappingRole::relay_status;
        else if (strcmp(setting->valuestring, "lightMode") == 0) role = bridge::MappingRole::light_mode;
        else {
            cJSON_Delete(body);
            return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Unknown setting");
        }
        err = tuya_bridge_send_setting(static_cast<uint16_t>(dev_idx), role,
                                       device_id->valuestring, value->valuestring);
        cJSON_Delete(body);
        if (err != ESP_OK) {
            ESP_LOGW(kTag, "Unable to send device setting: %s", esp_err_to_name(err));
            return httpd_resp_send_err(request, err == ESP_ERR_NOT_SUPPORTED ? HTTPD_404_NOT_FOUND :
                err == ESP_ERR_INVALID_ARG ? HTTPD_400_BAD_REQUEST : HTTPD_500_INTERNAL_SERVER_ERROR,
                "Unable to send device setting");
        }
        httpd_resp_set_type(request, "application/json");
        return httpd_resp_sendstr(request, "{\"ok\":true}");
    }
    cJSON *on = cJSON_GetObjectItem(body, "on");
    if (!on || (!cJSON_IsBool(on) && !cJSON_IsNumber(on))) {
        cJSON_Delete(body);
        httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                            "on must be boolean or number");
        return ESP_FAIL;
    }
    bool on_value = cJSON_IsBool(on)
                        ? cJSON_IsTrue(on)
                        : on->valueint != 0;

    cJSON_Delete(body);
    if (*index_start < '0' || *index_start > '9' ||
        strncmp(end, "/control", sizeof("/control") - 1) != 0 ||
        (end[sizeof("/control") - 1] != '\0' && end[sizeof("/control") - 1] != '?')) {
        httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                            "Invalid control URI");
        return ESP_FAIL;
    }
    tuya_device_snapshot device{};
    if (tuya_bridge_get_device(static_cast<uint16_t>(dev_idx), device) != ESP_OK ||
        device.dev_id[0] == '\0' ||
        tuya_bridge_power_dp(static_cast<uint16_t>(dev_idx)) == 0) {
        httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                            "Device has no configured DP");
        return ESP_FAIL;
    }
    err = tuya_bridge_send_power(static_cast<uint16_t>(dev_idx), on_value);
    if (err != ESP_OK) {
        httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                            "Unable to send Tuya DP");
        return err;
    }

    httpd_resp_set_type(request, "application/json");
    return httpd_resp_sendstr(request, "{\"ok\":true}");
}

esp_err_t devices_delete_handler(httpd_req_t *request)
{
    const char *slash = strrchr(request->uri, '/');
    if (!slash) {
        return ESP_FAIL;
    }

    char *end = nullptr;
    unsigned long value = strtoul(slash + 1, &end, 10);
    if (end == slash + 1 || *end != '\0' || value >= TUYA_DEVICE_COUNT) {
        httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                            "Invalid device index");
        return ESP_FAIL;
    }

    tuya_device_snapshot device{};
    if (tuya_bridge_get_device(static_cast<uint16_t>(value), device) != ESP_OK) {
        httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                            "Tuya bridge not initialized");
        return ESP_FAIL;
    }
    if (device.dev_id[0] == '\0') {
        httpd_resp_send_err(request, HTTPD_404_NOT_FOUND,
                            "Device not found");
        return ESP_FAIL;
    }

    DeviceChangeRecovery recovery;
    esp_err_t err = tuya_bridge_delete_device(static_cast<uint16_t>(value), recovery);
    if (err != ESP_OK) {
        if (recovery != DeviceChangeRecovery::none) {
            return send_device_change_error(request, recovery);
        }
        httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                            "Unable to delete device");
        return err;
    }

    httpd_resp_set_type(request, "application/json");
    return httpd_resp_sendstr(request, "{\"ok\":true}");
}

esp_err_t matter_get_handler(httpd_req_t *request)
{
    const auto codes = bridge::matter::get_onboarding_codes();
    const auto status = bridge::matter::get_status();
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "qr",
                            codes.qr_error == CHIP_NO_ERROR ? codes.qr : "");
    cJSON_AddStringToObject(root, "manual",
                            codes.manual_error == CHIP_NO_ERROR ? codes.manual : "");
    cJSON_AddBoolToObject(root, "windowOpen", status.window_open);
    return send_json(request, root, "Unable to encode Matter status");
}

esp_err_t matter_post_handler(httpd_req_t *request)
{
    cJSON *body = nullptr;
    esp_err_t err = read_request_json(request, &body);
    if (err != ESP_OK) {
        return err;
    }

    cJSON *action = cJSON_GetObjectItem(body, "action");
    CHIP_ERROR result = CHIP_NO_ERROR;
    if (action && cJSON_IsString(action) &&
        strcmp(action->valuestring, "open") == 0) {
        result = bridge::matter::request_window(bridge::matter::WindowAction::open);
    } else if (action && cJSON_IsString(action) &&
               strcmp(action->valuestring, "close") == 0) {
        result = bridge::matter::request_window(bridge::matter::WindowAction::close);
    } else {
        cJSON_Delete(body);
        httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
                            "action must be open or close");
        return ESP_FAIL;
    }

    cJSON_Delete(body);
    if (result != CHIP_NO_ERROR) {
        httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                            "Unable to change commissioning window");
        return ESP_FAIL;
    }

    httpd_resp_set_type(request, "application/json");
    return httpd_resp_sendstr(request, "{\"ok\":true}");
}

esp_err_t logs_get_handler(httpd_req_t *request)
{
    cJSON *root = cJSON_CreateArray();
    size_t start = s_live_log_count < kLiveLogLines
                       ? 0
                       : s_live_log_next;

    for (size_t i = 0; i < s_live_log_count; ++i) {
        size_t index = (start + i) % kLiveLogLines;
        cJSON_AddItemToArray(
            root,
            cJSON_CreateString(s_live_logs[index].text));
    }

    return send_json(request, root, "Unable to encode live logs");
}

esp_err_t logs_delete_handler(httpd_req_t *request)
{
    s_live_log_next = 0;
    s_live_log_count = 0;
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_sendstr(request, "{\"ok\":true}");
}

esp_err_t debug_get_handler(httpd_req_t *request)
{
#if !CONFIG_LOG_DYNAMIC_LEVEL_CONTROL || CONFIG_LOG_TAG_LEVEL_IMPL_NONE
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                              "Per-tag log level control is unavailable");
#else
    if (!s_debug_groups[0].valid || !s_debug_groups[1].valid) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                  "Debug settings unavailable after failed rollback");
    }
    cJSON *root = cJSON_CreateObject();
    if (!root || !cJSON_AddBoolToObject(root, "bridge", s_debug_groups[0].enabled) ||
        !cJSON_AddBoolToObject(root, "tuya", s_debug_groups[1].enabled)) {
        cJSON_Delete(root);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                  "Unable to encode debug settings");
    }
    return send_json(request, root, "Unable to encode debug settings");
#endif
}

esp_err_t debug_post_handler(httpd_req_t *request)
{
#if !CONFIG_LOG_DYNAMIC_LEVEL_CONTROL || CONFIG_LOG_TAG_LEVEL_IMPL_NONE
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                              "Per-tag log level control is unavailable");
#else
    cJSON *root = nullptr;
    esp_err_t err = read_request_json(request, &root);
    if (err != ESP_OK) return err;
    const cJSON *component = cJSON_GetObjectItemCaseSensitive(root, "component");
    const cJSON *enabled = cJSON_GetObjectItemCaseSensitive(root, "enabled");
    DebugGroup *group = nullptr;
    if (cJSON_IsString(component) && component->valuestring && cJSON_IsBool(enabled)) {
        for (auto &candidate : s_debug_groups) {
            if (std::strcmp(component->valuestring, candidate.name) == 0) {
                group = &candidate;
                break;
            }
        }
    }
    const bool requested = cJSON_IsTrue(enabled);
    cJSON_Delete(root);
    if (!group) return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid debug settings");
    if (!group->valid) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                  "Debug settings unavailable after failed rollback");
    }
#if CONFIG_LOG_MASTER_LEVEL
    if (requested && esp_log_get_level_master() < ESP_LOG_DEBUG) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                  "Master log level prevents debug logging");
    }
#endif
    if (requested != group->enabled) {
        esp_log_level_t current[sizeof(kBridgeDebugTags) / sizeof(kBridgeDebugTags[0])];
        for (size_t i = 0; i < group->count; ++i) {
            current[i] = esp_log_level_get(group->tags[i]);
        }
        for (size_t i = 0; i < group->count; ++i) {
            const esp_log_level_t level = requested ? ESP_LOG_DEBUG : group->previous_levels[i];
            esp_log_level_set(group->tags[i], level);
            if (esp_log_level_get(group->tags[i]) != level) {
                for (size_t j = 0; j <= i; ++j) {
                    esp_log_level_set(group->tags[j], current[j]);
                    if (esp_log_level_get(group->tags[j]) != current[j]) group->valid = false;
                }
                ESP_LOGE(kTag, "Unable to set debug level for %s", group->name);
                return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                          "Unable to set debug level");
            }
        }
        if (requested) {
            for (size_t i = 0; i < group->count; ++i) group->previous_levels[i] = current[i];
        }
        group->enabled = requested;
    }
    return debug_get_handler(request);
#endif
}

esp_err_t reconnect_policy_get_handler(httpd_req_t *request)
{
    const char *mode = tuya_bridge_get_reconnect_mode() == tuya_reconnect_mode::baseline
                           ? "{\"mode\":\"baseline\"}"
                           : "{\"mode\":\"jitter_limited\"}";
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_sendstr(request, mode);
}

esp_err_t reconnect_policy_post_handler(httpd_req_t *request)
{
    cJSON *root = nullptr;
    esp_err_t err = read_request_json(request, &root);
    if (err != ESP_OK) return err;
    const cJSON *mode = cJSON_GetObjectItemCaseSensitive(root, "mode");
    const bool baseline = cJSON_IsString(mode) && mode->valuestring &&
                          std::strcmp(mode->valuestring, "baseline") == 0;
    const bool jitter = cJSON_IsString(mode) && mode->valuestring &&
                        std::strcmp(mode->valuestring, "jitter_limited") == 0;
    cJSON_Delete(root);
    if (!baseline && !jitter) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid reconnect policy");
    }
    if (!tuya_bridge_set_reconnect_mode(baseline ? tuya_reconnect_mode::baseline
                                                 : tuya_reconnect_mode::jitter_limited)) {
        httpd_resp_set_status(request, "409 Conflict");
        httpd_resp_set_type(request, "application/json");
        return httpd_resp_sendstr(request, "{\"error\":\"connection_in_progress\"}");
    }
    return reconnect_policy_get_handler(request);
}

void add_flash_status(cJSON *flash)
{
    struct FlashCapacity {
        uint32_t app_free = 0;
        uint32_t unallocated = 0;
        esp_err_t app_error = ESP_ERR_NOT_FOUND;
        esp_err_t unallocated_error = ESP_FAIL;
    };
    static const FlashCapacity capacity = [] {
        FlashCapacity result;
        const esp_partition_t *running = esp_ota_get_running_partition();
        if (running) {
            const esp_partition_pos_t position = {running->address, running->size};
            esp_image_metadata_t metadata = {};
            result.app_error = esp_image_get_metadata(&position, &metadata);
            if (result.app_error == ESP_OK) {
                if (metadata.image_len > running->size) {
                    result.app_error = ESP_ERR_INVALID_SIZE;
                } else {
                    result.app_free = running->size - metadata.image_len;
                }
            }
        }
        if (result.app_error != ESP_OK) {
            ESP_LOGE(kTag, "Unable to read firmware flash capacity: %s",
                     esp_err_to_name(result.app_error));
        }

        uint32_t physical_size = 0;
        result.unallocated_error = esp_flash_get_physical_size(nullptr, &physical_size);
        if (result.unallocated_error == ESP_OK) {
            // Exclude the bootloader and partition-table sector from unassigned space.
            uint64_t reserved = CONFIG_PARTITION_TABLE_OFFSET +
                                esp_partition_get_main_flash_sector_size();
            for (auto iterator = esp_partition_find(
                     ESP_PARTITION_TYPE_ANY, ESP_PARTITION_SUBTYPE_ANY, nullptr);
                 iterator; iterator = esp_partition_next(iterator)) {
                const esp_partition_t *partition = esp_partition_get(iterator);
                reserved += partition->size;
                if (static_cast<uint64_t>(partition->address) + partition->size > physical_size) {
                    result.unallocated_error = ESP_ERR_INVALID_SIZE;
                }
            }
            if (reserved > physical_size) {
                result.unallocated_error = ESP_ERR_INVALID_SIZE;
            }
            if (result.unallocated_error == ESP_OK) {
                result.unallocated = static_cast<uint32_t>(physical_size - reserved);
            }
        }
        if (result.unallocated_error != ESP_OK) {
            ESP_LOGE(kTag, "Unable to read unallocated flash capacity: %s",
                     esp_err_to_name(result.unallocated_error));
        }
        return result;
    }();

    if (capacity.app_error == ESP_OK) {
        cJSON_AddNumberToObject(flash, "appFreeBytes", capacity.app_free);
    } else {
        cJSON_AddNullToObject(flash, "appFreeBytes");
        cJSON_AddStringToObject(flash, "appError", esp_err_to_name(capacity.app_error));
    }
    if (capacity.unallocated_error == ESP_OK) {
        cJSON_AddNumberToObject(flash, "unallocatedBytes", capacity.unallocated);
    } else {
        cJSON_AddNullToObject(flash, "unallocatedBytes");
        cJSON_AddStringToObject(flash, "unallocatedError",
                              esp_err_to_name(capacity.unallocated_error));
    }
}

void add_nvs_status(cJSON *nvs)
{
    nvs_stats_t stats{};
    const esp_err_t err = nvs_get_stats(nullptr, &stats);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Unable to read NVS statistics: %s", esp_err_to_name(err));
        cJSON_AddNullToObject(nvs, "usedEntries");
        cJSON_AddNullToObject(nvs, "availableEntries");
        cJSON_AddNullToObject(nvs, "totalEntries");
        cJSON_AddStringToObject(nvs, "error", esp_err_to_name(err));
        return;
    }
    cJSON_AddNumberToObject(nvs, "usedEntries", static_cast<double>(stats.used_entries));
    cJSON_AddNumberToObject(nvs, "availableEntries", static_cast<double>(stats.available_entries));
    cJSON_AddNumberToObject(nvs, "totalEntries", static_cast<double>(stats.total_entries));
}

esp_err_t status_get_handler(httpd_req_t *request)
{
    cJSON *root = cJSON_CreateObject();
    if (!root || !cJSON_AddStringToObject(root, "firmwareVersion", esp_app_get_description()->version)) {
        cJSON_Delete(root);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                  "Unable to encode firmware version");
    }
    cJSON_AddNumberToObject(root, "devices", tuya_bridge_device_count());
    cJSON_AddNumberToObject(root, "capacity", TUYA_DEVICE_COUNT);
    cJSON_AddNumberToObject(root, "freeHeap", esp_get_free_heap_size());
    cJSON_AddNumberToObject(root, "freeInternal",
                            heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    cJSON_AddNumberToObject(root, "freePsram",
                            heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    cJSON *flash = cJSON_AddObjectToObject(root, "flash");
    if (!flash) {
        cJSON_Delete(root);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                  "Unable to encode flash status");
    }
    add_flash_status(flash);
    cJSON *nvs = cJSON_AddObjectToObject(root, "nvs");
    if (!nvs) {
        cJSON_Delete(root);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                  "Unable to encode NVS status");
    }
    add_nvs_status(nvs);
    cJSON_AddNumberToObject(root, "uptimeSeconds",
                            static_cast<double>(esp_timer_get_time() / 1000000LL));
    const auto last_error = bridge::recent_error();
    cJSON_AddStringToObject(root, "lastError", last_error.device_error.data());
    cJSON_AddNumberToObject(root, "deviceErrors15m", last_error.device_error_count);

    char ssid[33] = "";
    wifi_ap_record_t ap_info;
    if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
        memcpy(ssid, ap_info.ssid, sizeof(ssid) - 1);
        ssid[sizeof(ssid) - 1] = '\0';
    }
    cJSON_AddStringToObject(root, "ssid", ssid);

    uint8_t mac[6] = {};
    char mac_string[18] = "";
    if (esp_wifi_get_mac(WIFI_IF_STA, mac) == ESP_OK) {
        snprintf(mac_string, sizeof(mac_string),
                 "%02X:%02X:%02X:%02X:%02X:%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }
    cJSON_AddStringToObject(root, "mac", mac_string);

    const auto matter = bridge::matter::get_status();
    cJSON_AddBoolToObject(root, "commissioningWindowOpen", matter.window_open);
    cJSON_AddNumberToObject(root, "fabricCount", matter.fabric_count);

    char ip_string[16] = "0.0.0.0";
    char gateway_string[16] = "0.0.0.0";
    esp_netif_t *station = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (station) {
        esp_netif_ip_info_t ip_info;
        if (esp_netif_get_ip_info(station, &ip_info) == ESP_OK) {
            esp_ip4addr_ntoa(&ip_info.ip, ip_string, sizeof(ip_string));
            esp_ip4addr_ntoa(&ip_info.gw, gateway_string, sizeof(gateway_string));
        }
    }
    cJSON_AddStringToObject(root, "ip", ip_string);
    cJSON_AddStringToObject(root, "gateway", gateway_string);

    return send_json(request, root, "Unable to encode system status");
}

esp_err_t https_redirect_handler(httpd_req_t *request)
{
    esp_netif_t *station = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ip = {};
    if (!station || esp_netif_get_ip_info(station, &ip) != ESP_OK || ip.ip.addr == 0) {
        ESP_LOGW(kTag, "Cannot redirect to HTTPS without a station IP");
        httpd_resp_set_status(request, "503 Service Unavailable");
        return httpd_resp_sendstr(request, "HTTPS address unavailable");
    }
    char address[16];
    esp_ip4addr_ntoa(&ip.ip, address, sizeof(address));
    char location[40];
    snprintf(location, sizeof(location), "https://%s/", address);
    httpd_resp_set_status(request, "308 Permanent Redirect");
    httpd_resp_set_hdr(request, "Location", location);
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request, nullptr, 0);
}

esp_err_t protected_handler(httpd_req_t *request)
{
    if (!bridge::web_auth::authorize(request)) return ESP_FAIL;
    httpd_resp_set_hdr(request, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(request, "Content-Security-Policy", "frame-ancestors 'none'");
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
    if (std::strncmp(request->uri, "/api/", 5) == 0) {
        httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    }
    auto *route = static_cast<httpd_uri_t *>(request->user_ctx);
    return route->handler(request);
}

} // namespace

void tuya_log_capture_start(void)
{
    if (s_original_log_vprintf == nullptr) {
        s_original_log_vprintf = esp_log_set_vprintf(live_log_vprintf);
    }
}

esp_err_t tuya_web_server_start(void)
{
    esp_err_t err = bridge::web_auth::initialize();
    if (err != ESP_OK) return err;
    httpd_ssl_config_t config = HTTPD_SSL_CONFIG_DEFAULT();
    config.httpd.task_priority = 5;
    config.httpd.stack_size = 16384;
    config.httpd.uri_match_fn = httpd_uri_match_wildcard;
    config.httpd.max_uri_handlers = kMaxUriHandlers;
    config.httpd.max_open_sockets = 8;
    config.httpd.lru_purge_enable = true;
    err = tuya_web_tls_configure(config);
    if (err != ESP_OK) return err;

    httpd_handle_t server = nullptr;
    err = httpd_ssl_start(&server, &config);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Unable to start HTTPS: %s", esp_err_to_name(err));
        return err;
    }

    static httpd_uri_t routes[] = {
        {"/", HTTP_GET, root_handler, nullptr},
        {"/favicon.svg", HTTP_GET, favicon_handler, nullptr},
        {"/styles.css", HTTP_GET, styles_handler, nullptr},
        {"/app.js", HTTP_GET, javascript_handler, nullptr},
        {"/qrcode.min.js", HTTP_GET, qrcode_handler, nullptr},
        {"/api/devices", HTTP_GET, devices_get_handler, nullptr},
        {"/api/mapping-rules", HTTP_GET, mapping_rules_get_handler, nullptr},
        {"/api/devices", HTTP_POST, devices_post_handler, nullptr},
        {"/api/devices/export", HTTP_POST, devices_export_handler, nullptr},
        {"/api/devices/*", HTTP_DELETE, devices_delete_handler, nullptr},
        {"/api/devices/*", HTTP_POST, devices_control_handler, nullptr},
        {"/api/matter", HTTP_GET, matter_get_handler, nullptr},
        {"/api/matter", HTTP_POST, matter_post_handler, nullptr},
        {"/api/status", HTTP_GET, status_get_handler, nullptr},
        {"/api/reboot", HTTP_POST, reboot_post_handler, nullptr},
        {"/api/reset-nvs", HTTP_POST, reset_nvs_post_handler, nullptr},
        {"/api/display", HTTP_GET, display_get_handler, nullptr},
        {"/api/display", HTTP_POST, display_post_handler, nullptr},
        {"/api/led", HTTP_GET, led_get_handler, nullptr},
        {"/api/led", HTTP_POST, led_post_handler, nullptr},
        {"/api/logs", HTTP_GET, logs_get_handler, nullptr},
        {"/api/logs", HTTP_DELETE, logs_delete_handler, nullptr},
        {"/api/debug", HTTP_GET, debug_get_handler, nullptr},
        {"/api/debug", HTTP_POST, debug_post_handler, nullptr},
        {"/api/reconnect-policy", HTTP_GET, reconnect_policy_get_handler, nullptr},
        {"/api/reconnect-policy", HTTP_POST, reconnect_policy_post_handler, nullptr},
        {"/api/auth/logout", HTTP_POST, bridge::web_auth::logout, nullptr},
        {"/api/auth/presence", HTTP_POST, bridge::web_auth::presence, nullptr},
        {"/api/ota", HTTP_GET, bridge::ota::status, nullptr},
        {"/api/ota", HTTP_POST, bridge::ota::upload, nullptr},
    };

    for (httpd_uri_t &route : routes) {
        httpd_uri_t protected_route = route;
        protected_route.handler = protected_handler;
        protected_route.user_ctx = &route;
        err = httpd_register_uri_handler(server, &protected_route);
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "Failed to register %s", route.uri);
            httpd_ssl_stop(server);
            return err;
        }
    }
    const httpd_uri_t public_routes[] = {
        {"/auth", HTTP_GET, bridge::web_auth::page, nullptr},
        {"/recovery", HTTP_GET, bridge::web_auth::recovery_page, nullptr},
        {"/auth.js", HTTP_GET, bridge::web_auth::script, nullptr},
        {"/api/auth/login", HTTP_POST, bridge::web_auth::login, nullptr},
        {"/api/auth/setup", HTTP_POST, bridge::web_auth::setup, nullptr},
    };
    static_assert(sizeof(routes) / sizeof(routes[0]) +
                  sizeof(public_routes) / sizeof(public_routes[0]) <= kMaxUriHandlers,
                  "Increase kMaxUriHandlers for the registered HTTPS routes");
    for (const httpd_uri_t &route : public_routes) {
        err = httpd_register_uri_handler(server, &route);
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "Failed to register %s", route.uri);
            httpd_ssl_stop(server);
            return err;
        }
    }

    httpd_config_t redirect_config = HTTPD_DEFAULT_CONFIG();
    redirect_config.uri_match_fn = httpd_uri_match_wildcard;
    redirect_config.max_uri_handlers = 1;
    redirect_config.max_open_sockets = 2;
    redirect_config.lru_purge_enable = true;
    httpd_handle_t redirect_server = nullptr;
    err = httpd_start(&redirect_server, &redirect_config);
    if (err == ESP_OK) {
        const httpd_uri_t redirect = {"/*", HTTP_GET, https_redirect_handler, nullptr};
        err = httpd_register_uri_handler(redirect_server, &redirect);
    }
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Unable to start HTTP redirect: %s", esp_err_to_name(err));
        if (redirect_server) httpd_stop(redirect_server);
        httpd_ssl_stop(server);
        return err;
    }
    ESP_LOGI(kTag, "HTTPS server started on port %u; HTTP only redirects", config.port_secure);
    return ESP_OK;
}

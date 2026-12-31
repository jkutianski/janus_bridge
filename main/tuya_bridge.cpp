#include "tuya_bridge.h"
#include "tuya_liveness.h"
#include "device_operation_gate.h"
#include "dp_mapping.h"
#include "matter_endpoint_restore.h"
#include "recent_error.h"
#include "reconnect_policy.h"
#include "status_led.h"

#include <cstring>
#include <algorithm>
#include <fcntl.h>
#include <errno.h>
#include <arpa/inet.h>
#include <lwip/sockets.h>
#include <lwip/netdb.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <nvs_flash.h>
#include <nvs.h>
#include <esp_log.h>
#include <esp_heap_caps.h>
#include <esp_matter.h>
#include <esp_matter_core.h>
#include <esp_timer.h>
#include <esp_random.h>
#include <cJSON.h>
#include <ctime>
#include <inttypes.h>
#include <limits>
#include <atomic>
#include <mutex>

#include <app/clusters/on-off-server/on-off-server.h>
#include <app/clusters/window-covering-server/window-covering-server.h>
#include <app-common/zap-generated/attributes/Accessors.h>

using namespace esp_matter;
using namespace esp_matter::attribute;
using namespace esp_matter::endpoint;
using namespace chip::app::Clusters;

extern const uint8_t profiles_json_start[] asm("_binary_profiles_json_start");

namespace {

constexpr int kReconnectDelayMs = 2000;
constexpr int kReceiveTimeoutMs = 100;
constexpr int kSelectTimeoutMs = 100;
constexpr char kTag[] = "tuya-bridge";
constexpr char kDiagnosticsTag[] = "bridge-diagnostics";
constexpr char kNvsNamespace[] = "tuya";

tuya_device_t *tuya_devs = nullptr;
node_t *matter_node = nullptr;
endpoint_t *matter_aggregator = nullptr;
struct EndpointRoute {
    uint16_t endpoint = 0;
    uint16_t dp = 0;
};
EndpointRoute endpoint_routes[TUYA_DEVICE_COUNT][TUYA_DPS_PER_DEVICE];
portMUX_TYPE endpoint_lock = portMUX_INITIALIZER_UNLOCKED;
DeviceOperationGate device_gates[TUYA_DEVICE_COUNT];
std::atomic<uint16_t> configured_devices{0};
uint16_t saved_matter_ep[TUYA_DEVICE_COUNT][TUYA_DPS_PER_DEVICE] = {};
bool endpoints_need_rebuild[TUYA_DEVICE_COUNT] = {};
bool persistence_uncertain[TUYA_DEVICE_COUNT] = {};
portMUX_TYPE power_state_lock = portMUX_INITIALIZER_UNLOCKED;
tuya_power_state power_states[TUYA_DEVICE_COUNT] = {};
bool reachable_states[TUYA_DEVICE_COUNT] = {};
TuyaLiveness liveness[TUYA_DEVICE_COUNT];
portMUX_TYPE liveness_lock = portMUX_INITIALIZER_UNLOCKED;
std::vector<bridge::profiles::Profile> device_profiles;
using Reconnect = ReconnectPolicy<TUYA_DEVICE_COUNT>;
Reconnect reconnect_policy;
portMUX_TYPE reconnect_lock = portMUX_INITIALIZER_UNLOCKED;
bool attempted_devices[TUYA_DEVICE_COUNT] = {};
bool active_connections[TUYA_DEVICE_COUNT] = {};
struct NetworkCounters {
    uint32_t attempts = 0;
    uint32_t reconnects = 0;
    uint32_t successes = 0;
    uint32_t enomem = 0;
    uint32_t active = 0;
};
NetworkCounters network_counters;

void set_endpoint_route(uint16_t dev_idx, uint16_t slot, uint16_t endpoint, uint16_t dp)
{
    portENTER_CRITICAL(&endpoint_lock);
    endpoint_routes[dev_idx][slot] = {endpoint, dp};
    portEXIT_CRITICAL(&endpoint_lock);
}

void record_enomem(int error)
{
    if (error != ENOMEM) return;
    portENTER_CRITICAL(&reconnect_lock);
    ++network_counters.enomem;
    portEXIT_CRITICAL(&reconnect_lock);
}

const bridge::profiles::Profile *device_profile(const tuya_device_t &device)
{
    return device.profile[0] ? bridge::profiles::find(device_profiles, device.profile) : nullptr;
}

void set_power_state(uint16_t dev_idx, tuya_power_state state)
{
    portENTER_CRITICAL(&power_state_lock);
    power_states[dev_idx] = state;
    portEXIT_CRITICAL(&power_state_lock);
}

void set_reachable(uint16_t dev_idx, bool reachable)
{
    portENTER_CRITICAL(&power_state_lock);
    bool changed = reachable_states[dev_idx] != reachable;
    reachable_states[dev_idx] = reachable;
    if (!reachable) power_states[dev_idx] = tuya_power_state::unknown;
    portEXIT_CRITICAL(&power_state_lock);
    if (!changed) return;

    esp_matter_attr_val_t value = esp_matter_bool(reachable);
    for (uint16_t slot = 0; slot < TUYA_DPS_PER_DEVICE; ++slot) {
        uint16_t endpoint_id = tuya_devs[dev_idx].matter_ep[slot];
        if (!endpoint_id) continue;
        esp_err_t err = esp_matter::attribute::report(
            endpoint_id, BridgedDeviceBasicInformation::Id,
            BridgedDeviceBasicInformation::Attributes::Reachable::Id, &value);
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "Failed to update reachability for device %u endpoint %u: %s",
                     dev_idx, endpoint_id, esp_err_to_name(err));
        }
    }
}

void set_device_error(uint16_t dev_idx, const char *error)
{
    tuya_device_t &device = tuya_devs[dev_idx];
    strlcpy(device.last_error, error, sizeof(device.last_error));
    if (error[0]) {
        bridge::record_error(device.dev_id, dev_idx, error);
    }
}

void disconnect_device(uint16_t dev_idx, const char *reason)
{
    tuya_device_t &device = tuya_devs[dev_idx];
    portENTER_CRITICAL(&reconnect_lock);
    int fd = device.socket_fd;
    device.socket_fd = -1;
    device_gates[dev_idx].invalidate_socket();
    if (active_connections[dev_idx]) {
        active_connections[dev_idx] = false;
        --network_counters.active;
    }
    portEXIT_CRITICAL(&reconnect_lock);
    device.session_ready = false;
    if (fd >= 0) close(fd);
    if (reason) set_device_error(dev_idx, reason);
    set_reachable(dev_idx, false);
}

void record_device_response(uint16_t dev_idx)
{
    portENTER_CRITICAL(&liveness_lock);
    liveness[dev_idx].response(esp_timer_get_time());
    portEXIT_CRITICAL(&liveness_lock);
    set_reachable(dev_idx, true);
}

void remove_legacy_device_keys(nvs_handle_t handle, uint16_t dev_idx)
{
    char key[16];
    const auto erase = [&](const char *name) {
        esp_err_t err = nvs_erase_key(handle, name);
        if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
            ESP_LOGW(kTag, "Failed to remove legacy device key %s: %s",
                     name, esp_err_to_name(err));
        }
    };
    const char *fields[] = {"ip", "id", "key", "ver", "name", "type", "prof", "pver", "dps"};
    for (const char *field : fields) {
        snprintf(key, sizeof(key), "dev%u.%s", dev_idx, field);
        erase(key);
    }
    for (uint16_t slot = 0; slot < TUYA_DPS_PER_DEVICE; ++slot) {
        snprintf(key, sizeof(key), "dev%u.dp%u", dev_idx, slot);
        erase(key);
        snprintf(key, sizeof(key), "dev%u.ep%u", dev_idx, slot);
        erase(key);
    }
    esp_err_t err = nvs_commit(handle);
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "Failed to commit legacy key cleanup for device %u: %s",
                 dev_idx, esp_err_to_name(err));
    }
}

DeviceConfig device_config(const tuya_device_t &device)
{
    DeviceConfig config;
    memcpy(config.name, device.name, sizeof(config.name));
    memcpy(config.ip, device.ip, sizeof(config.ip));
    memcpy(config.dev_id, device.dev_id, sizeof(config.dev_id));
    memcpy(config.local_key, device.local_key, sizeof(config.local_key));
    memcpy(config.type, device.type, sizeof(config.type));
    memcpy(config.profile, device.profile, sizeof(config.profile));
    config.dp_count = device.dp_count;
    config.version = device.version;
    memcpy(config.dp_id, device.dp_id, sizeof(config.dp_id));
    return config;
}

void apply_device_config(tuya_device_t &device, const DeviceConfig &config)
{
    memcpy(device.name, config.name, sizeof(device.name));
    memcpy(device.ip, config.ip, sizeof(device.ip));
    memcpy(device.dev_id, config.dev_id, sizeof(device.dev_id));
    memcpy(device.local_key, config.local_key, sizeof(device.local_key));
    memcpy(device.type, config.type, sizeof(device.type));
    memcpy(device.profile, config.profile, sizeof(device.profile));
    device.dp_count = config.dp_count;
    device.version = config.version;
    memcpy(device.dp_id, config.dp_id, sizeof(device.dp_id));
}

esp_err_t make_device_record(uint16_t dev_idx, const DeviceConfig &config, DeviceRecord &record)
{
    record.active = 1;
    record.config = config;
    memcpy(record.endpoints, saved_matter_ep[dev_idx], sizeof(record.endpoints));
    if (config.profile[0]) {
        const auto *profile = bridge::profiles::find(device_profiles, config.profile);
        if (!profile) return ESP_ERR_INVALID_STATE;
        record.profile_fingerprint = bridge::profiles::fingerprint(*profile);
    }
    return valid_device_record(record) ? ESP_OK : ESP_ERR_INVALID_ARG;
}

esp_err_t load_device(uint16_t dev_idx)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(kNvsNamespace, NVS_READONLY, &handle);
    if (err != ESP_OK) {
        return err;
    }

    DeviceRecord record;
    err = read_device_record(handle, dev_idx, record);
    if (err == ESP_OK) {
        nvs_close(handle);
        if (!record.active) return ESP_ERR_NVS_NOT_FOUND;
        if (record.config.profile[0]) {
            const auto *profile = bridge::profiles::find(device_profiles, record.config.profile);
            if (!profile || record.profile_fingerprint != bridge::profiles::fingerprint(*profile)) {
                ESP_LOGE(kTag, "Saved profile is missing or changed for device %u", dev_idx);
                return ESP_ERR_INVALID_STATE;
            }
        }
        apply_device_config(tuya_devs[dev_idx], record.config);
        memcpy(saved_matter_ep[dev_idx], record.endpoints, sizeof(record.endpoints));
        return ESP_OK;
    }
    if (err != ESP_ERR_NVS_NOT_FOUND) {
        nvs_close(handle);
        return err;
    }

    char key[16];
    snprintf(key, sizeof(key), "dev%u.ip", dev_idx);
    size_t len = sizeof(tuya_devs[dev_idx].ip);
    err = nvs_get_str(handle, key, tuya_devs[dev_idx].ip, &len);
    if (err != ESP_OK) {
        nvs_close(handle);
        return err;
    }

    snprintf(key, sizeof(key), "dev%u.id", dev_idx);
    len = sizeof(tuya_devs[dev_idx].dev_id);
    err = nvs_get_str(handle, key, tuya_devs[dev_idx].dev_id, &len);
    if (err != ESP_OK) {
        nvs_close(handle);
        return err == ESP_ERR_NVS_NOT_FOUND ? ESP_ERR_INVALID_STATE : err;
    }

    snprintf(key, sizeof(key), "dev%u.key", dev_idx);
    len = sizeof(tuya_devs[dev_idx].local_key);
    err = nvs_get_str(handle, key, tuya_devs[dev_idx].local_key, &len);
    if (err != ESP_OK) {
        nvs_close(handle);
        return err == ESP_ERR_NVS_NOT_FOUND ? ESP_ERR_INVALID_STATE : err;
    }

    uint8_t version = 33;
    snprintf(key, sizeof(key), "dev%u.ver", dev_idx);
    nvs_get_u8(handle, key, &version);
    tuya_devs[dev_idx].version =
        version == 35 ? tuya_protocol_version::V35 :
        version == 34 ? tuya_protocol_version::V34 :
                        tuya_protocol_version::V33;

    snprintf(key, sizeof(key), "dev%u.name", dev_idx);
    len = sizeof(tuya_devs[dev_idx].name);
    nvs_get_str(handle, key, tuya_devs[dev_idx].name, &len);

    snprintf(key, sizeof(key), "dev%u.type", dev_idx);
    len = sizeof(tuya_devs[dev_idx].type);
    nvs_get_str(handle, key, tuya_devs[dev_idx].type, &len);

    snprintf(key, sizeof(key), "dev%u.prof", dev_idx);
    len = sizeof(tuya_devs[dev_idx].profile);
    err = nvs_get_str(handle, key, tuya_devs[dev_idx].profile, &len);
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
        nvs_close(handle);
        return err;
    }
    if (tuya_devs[dev_idx].profile[0]) {
        const auto *profile = device_profile(tuya_devs[dev_idx]);
        uint32_t saved_fingerprint = 0;
        snprintf(key, sizeof(key), "dev%u.pver", dev_idx);
        err = nvs_get_u32(handle, key, &saved_fingerprint);
        if (err != ESP_OK || !profile ||
            saved_fingerprint != bridge::profiles::fingerprint(*profile)) {
            ESP_LOGE(kTag, "Saved profile is missing or changed for device %u", dev_idx);
            nvs_close(handle);
            return ESP_ERR_INVALID_STATE;
        }
    }

    snprintf(key, sizeof(key), "dev%u.dps", dev_idx);
    nvs_get_u16(handle, key, &tuya_devs[dev_idx].dp_count);
    if (tuya_devs[dev_idx].dp_count == 0 ||
        tuya_devs[dev_idx].dp_count > TUYA_DPS_PER_DEVICE) {
        tuya_devs[dev_idx].dp_count = TUYA_DPS_PER_DEVICE;
    }

    for (uint16_t slot = 0; slot < TUYA_DPS_PER_DEVICE; ++slot) {
        snprintf(key, sizeof(key), "dev%u.dp%u", dev_idx, slot);
        if (nvs_get_u16(handle, key, &tuya_devs[dev_idx].dp_id[slot]) != ESP_OK ||
            tuya_devs[dev_idx].dp_id[slot] == 0) {
            tuya_devs[dev_idx].dp_id[slot] = slot + 1;
        }
        snprintf(key, sizeof(key), "dev%u.ep%u", dev_idx, slot);
        esp_err_t endpoint_err = nvs_get_u16(handle, key, &saved_matter_ep[dev_idx][slot]);
        if (endpoint_err != ESP_OK && endpoint_err != ESP_ERR_NVS_NOT_FOUND) {
            nvs_close(handle);
            return endpoint_err;
        }
    }

    nvs_close(handle);
    return ESP_OK;
}

esp_err_t save_device(uint16_t dev_idx, const DeviceRecord &record)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(kNvsNamespace, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }

    err = write_device_record(handle, dev_idx, record);
    nvs_close(handle);
    return err;
}

void quarantine_device_change(uint16_t dev_idx, DeviceChangeRecovery recovery)
{
    persistence_uncertain[dev_idx] = true;
    disconnect_device(dev_idx, recovery == DeviceChangeRecovery::uncertain
                                   ? "NVS error; restart required" : "Restart required");
    delete tuya_devs[dev_idx].codec;
    tuya_devs[dev_idx].codec = nullptr;
}

esp_err_t restore_device_record(uint16_t dev_idx, const DeviceRecord &previous)
{
    esp_err_t err = save_device(dev_idx, previous);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Failed to restore previous device %u configuration: %s",
                 dev_idx, esp_err_to_name(err));
    }
    return err;
}

esp_err_t save_device_endpoint(uint16_t dev_idx, uint16_t slot, uint16_t endpoint_id)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(kNvsNamespace, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }
    DeviceRecord record;
    err = read_device_record(handle, dev_idx, record);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = make_device_record(dev_idx, device_config(tuya_devs[dev_idx]), record);
    }
    if (err == ESP_OK && !record.active) err = ESP_ERR_INVALID_STATE;
    if (err == ESP_OK) {
        record.endpoints[slot] = endpoint_id;
        err = write_device_record(handle, dev_idx, record);
    }
    nvs_close(handle);
    return err;
}

esp_err_t send_tuya_frame(uint16_t dev_idx, const std::vector<uint8_t> &frame);

esp_err_t connect_device_impl(uint16_t dev_idx)
{
    tuya_device_t &device = tuya_devs[dev_idx];
    disconnect_device(dev_idx, nullptr);
    if (device.ip[0] == '\0' || device.dev_id[0] == '\0') {
        return ESP_ERR_INVALID_STATE;
    }

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(6668);
    if (inet_pton(AF_INET, device.ip, &address.sin_addr) != 1) {
        ESP_LOGE(kTag, "Invalid IPv4 address for device %u: %s", dev_idx, device.ip);
        set_device_error(dev_idx, "Invalid IP address");
        return ESP_ERR_INVALID_ARG;
    }

    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) {
        const int error = errno;
        record_enomem(error);
        ESP_LOGW(kTag, "socket() failed for device %u: errno=%d", dev_idx, error);
        return ESP_FAIL;
    }

    struct timeval timeout {
        .tv_sec = kReceiveTimeoutMs / 1000,
        .tv_usec = (kReceiveTimeoutMs % 1000) * 1000,
    };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);

    if (connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) < 0) {
        const int error = errno;
        if (error != EINPROGRESS) {
            record_enomem(error);
            close(fd);
            ESP_LOGW(kTag, "connect() failed for %s: errno=%d", device.ip, error);
            return ESP_FAIL;
        }
    }

    fd_set writable;
    FD_ZERO(&writable);
    FD_SET(fd, &writable);
    timeval connect_timeout {
        .tv_sec = 1,
        .tv_usec = 0,
    };
    int connected = select(fd + 1, nullptr, &writable, nullptr, &connect_timeout);
    if (connected <= 0 || !FD_ISSET(fd, &writable)) {
        if (connected < 0) record_enomem(errno);
        close(fd);
        ESP_LOGW(kTag, "TCP connection timeout for %s", device.ip);
        return ESP_FAIL;
    }

    int socket_error = 0;
    socklen_t socket_error_size = sizeof(socket_error);
    int option_result = getsockopt(fd, SOL_SOCKET, SO_ERROR,
                                   &socket_error, &socket_error_size);
    if (option_result != 0 || socket_error != 0) {
        record_enomem(option_result != 0 ? errno : socket_error);
        close(fd);
        ESP_LOGW(kTag, "TCP connection refused for %s", device.ip);
        return ESP_FAIL;
    }

    portENTER_CRITICAL(&reconnect_lock);
    device.socket_fd = fd;
    device_gates[dev_idx].invalidate_socket();
    if (!active_connections[dev_idx]) {
        active_connections[dev_idx] = true;
        ++network_counters.active;
    }
    portEXIT_CRITICAL(&reconnect_lock);
    portENTER_CRITICAL(&liveness_lock);
    liveness[dev_idx].connected(esp_timer_get_time());
    portEXIT_CRITICAL(&liveness_lock);
    device.sequence = (device.sequence == 0) ? 1 : device.sequence + 1;
    device.rx_length = 0;
    device.session_started = false;
    device.session_ready =
        device.version == tuya_protocol_version::V33;

    if (!device.codec) {
        uint8_t key[16] = {};
        size_t key_length = strnlen(device.local_key, sizeof(device.local_key));
        if (key_length != 16) {
            set_device_error(dev_idx, "Local key must be 16 bytes");
            disconnect_device(dev_idx, nullptr);
            return ESP_ERR_INVALID_ARG;
        }
        memcpy(key, device.local_key, 16);
        tuya::ProtocolVersion version =
            device.version == tuya_protocol_version::V35 ? tuya::ProtocolVersion::V35 :
            device.version == tuya_protocol_version::V34 ? tuya::ProtocolVersion::V34 :
                                                          tuya::ProtocolVersion::V33;
        device.codec = new tuya::Codec(version, key);
    } else {
        device.codec->reset_session();
    }

    if (device.version != tuya_protocol_version::V33) {
        std::vector<uint8_t> frame;
        if (!device.codec->start_session(device.sequence, frame)) {
            set_device_error(dev_idx, "Session start failed");
            disconnect_device(dev_idx, nullptr);
            return ESP_FAIL;
        }
        ESP_LOGI(kTag, "Sending Tuya session start to %s", device.ip);
        if (send_tuya_frame(dev_idx, frame) != ESP_OK) {
            return ESP_FAIL;
        }
        device.session_started = true;
    } else {
        std::vector<uint8_t> frame = device.codec->encode(
            tuya::CMD_DP_QUERY, "{}", device.sequence);
        if (send_tuya_frame(dev_idx, frame) != ESP_OK) {
            return ESP_FAIL;
        }
    }

    ESP_LOGI(kTag, "Device %u connected to %s", dev_idx, device.ip);
    return ESP_OK;
}

esp_err_t connect_device(uint16_t dev_idx, bool automatic)
{
    const int64_t now = esp_timer_get_time();
    const uint32_t jitter = esp_random() % 2001;
    portENTER_CRITICAL(&reconnect_lock);
    const bool admitted = reconnect_policy.begin(dev_idx, automatic, now, jitter);
    if (admitted) {
        ++network_counters.attempts;
        if (attempted_devices[dev_idx]) ++network_counters.reconnects;
        attempted_devices[dev_idx] = true;
    }
    portEXIT_CRITICAL(&reconnect_lock);
    if (!admitted) return ESP_ERR_INVALID_STATE;

    esp_err_t result = connect_device_impl(dev_idx);
    const int64_t finished_at = esp_timer_get_time();
    const uint32_t next_jitter = esp_random() % 2001;
    portENTER_CRITICAL(&reconnect_lock);
    if (result == ESP_OK) ++network_counters.successes;
    reconnect_policy.finish(dev_idx, result == ESP_OK, finished_at, next_jitter);
    portEXIT_CRITICAL(&reconnect_lock);
    return result;
}

esp_err_t report_matter_dp(uint16_t endpoint, uint32_t cluster, uint32_t attribute,
                           esp_matter_attr_val_t *value)
{
    const esp_err_t err = esp_matter::attribute::report(endpoint, cluster, attribute, value);
    if (err == ESP_OK) bridge::led::indicate_activity(bridge::led::State::matter);
    return err;
}

void route_tuya_dp(uint16_t dev_idx, uint16_t dp_id, esp_matter_attr_val_t value)
{
    if (dev_idx >= TUYA_DEVICE_COUNT) {
        return;
    }

    const tuya_device_t &device = tuya_devs[dev_idx];
    if (device.profile[0]) {
        const auto *profile = device_profile(device);
        const auto *mapping = profile ? bridge::profiles::find_dp(*profile, dp_id) : nullptr;
        if (!mapping || !mapping->report || !device.matter_ep[0]) return;

        uint32_t cluster = 0;
        uint32_t attribute = 0;
        using bridge::profiles::Role;
        if (mapping->role == Role::onoff || mapping->role == Role::contact) {
            if (value.type != ESP_MATTER_VAL_TYPE_BOOLEAN) return;
            value.val.b = value.val.b != mapping->invert;
            if (mapping->role == Role::onoff) {
                cluster = OnOff::Id;
                attribute = OnOff::Attributes::OnOff::Id;
                set_power_state(dev_idx, value.val.b ? tuya_power_state::on : tuya_power_state::off);
            } else {
                cluster = BooleanState::Id;
                attribute = BooleanState::Attributes::StateValue::Id;
            }
        } else {
            if (value.type != ESP_MATTER_VAL_TYPE_INT32) return;
            const auto mapped = static_cast<uint8_t>(bridge::profiles::to_matter(*mapping, value.val.i32));
            if (mapping->role == Role::level) {
                cluster = LevelControl::Id;
                attribute = LevelControl::Attributes::CurrentLevel::Id;
                value.type = ESP_MATTER_VAL_TYPE_UINT8;
            } else {
                cluster = WindowCovering::Id;
                attribute = WindowCovering::Attributes::CurrentPositionLiftPercent100ths::Id;
                value.type = ESP_MATTER_VAL_TYPE_NULLABLE_UINT16;
            }
            if (mapping->role == Role::level) value.val.u8 = mapped;
            else value.val.u16 = static_cast<uint16_t>(mapped) * 100;
        }
        const esp_err_t err = report_matter_dp(device.matter_ep[0], cluster, attribute, &value);
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "Failed to report device %u DP %u: %s", dev_idx, dp_id, esp_err_to_name(err));
        }
        return;
    }

    for (uint16_t slot = 0; slot < tuya_devs[dev_idx].dp_count; ++slot) {
        if (tuya_devs[dev_idx].dp_id[slot] == dp_id &&
            tuya_devs[dev_idx].matter_ep[slot] != 0) {
            uint16_t endpoint_id = tuya_devs[dev_idx].matter_ep[slot];
            if (strcmp(tuya_devs[dev_idx].type, "dimmable") == 0 ||
                strcmp(tuya_devs[dev_idx].type, "rgb") == 0) {
                if (value.type == ESP_MATTER_VAL_TYPE_BOOLEAN) {
                    report_matter_dp(
                        endpoint_id, OnOff::Id,
                        OnOff::Attributes::OnOff::Id, &value);
                } else if (value.type == ESP_MATTER_VAL_TYPE_INT32) {
                    esp_matter_attr_val_t level{};
                    level.type = ESP_MATTER_VAL_TYPE_UINT8;
                    int32_t level_value = value.val.i32;
                    if (level_value < 0) level_value = 0;
                    if (level_value > 254) level_value = 254;
                    level.val.u8 = static_cast<uint8_t>(level_value);
                    report_matter_dp(
                        endpoint_id,
                        chip::app::Clusters::LevelControl::Id,
                        chip::app::Clusters::LevelControl::Attributes::CurrentLevel::Id,
                        &level);
                }
            } else if (strcmp(tuya_devs[dev_idx].type, "cover") == 0 &&
                       value.type == ESP_MATTER_VAL_TYPE_INT32) {
                esp_matter_attr_val_t percentage{};
                percentage.type = ESP_MATTER_VAL_TYPE_NULLABLE_UINT16;
                int32_t percentage_value = value.val.i32;
                if (percentage_value < 0) percentage_value = 0;
                if (percentage_value > 100) percentage_value = 100;
                percentage.val.u16 = static_cast<uint16_t>(percentage_value) * 100;
                report_matter_dp(
                    endpoint_id,
                    chip::app::Clusters::WindowCovering::Id,
                    chip::app::Clusters::WindowCovering::Attributes::CurrentPositionLiftPercent100ths::Id,
                    &percentage);
            } else if (strcmp(tuya_devs[dev_idx].type, "sensor") == 0 &&
                       value.type == ESP_MATTER_VAL_TYPE_BOOLEAN) {
                report_matter_dp(
                    endpoint_id,
                    chip::app::Clusters::BooleanState::Id,
                    chip::app::Clusters::BooleanState::Attributes::StateValue::Id,
                    &value);
            } else {
                report_matter_dp(
                    endpoint_id, OnOff::Id,
                    OnOff::Attributes::OnOff::Id, &value);
            }
            return;
        }
    }

    ESP_LOGD(kTag, "No Matter endpoint mapped for device %u DP %u", dev_idx, dp_id);
}

esp_err_t send_tuya_frame(uint16_t dev_idx, const std::vector<uint8_t> &frame)
{
    if (dev_idx >= TUYA_DEVICE_COUNT ||
        tuya_devs[dev_idx].socket_fd < 0) {
        return ESP_ERR_INVALID_STATE;
    }
    if (frame.empty()) {
        set_device_error(dev_idx, "Frame encoding failed");
        ESP_LOGW(kTag, "Unable to encode Tuya frame for device %u", dev_idx);
        disconnect_device(dev_idx, nullptr);
        return ESP_FAIL;
    }

    size_t sent = 0;
    const int64_t deadline = esp_timer_get_time() + 1000000;
    while (sent < frame.size()) {
        ssize_t result = send(tuya_devs[dev_idx].socket_fd,
                              frame.data() + sent,
                              frame.size() - sent,
                              MSG_NOSIGNAL);
        if (result > 0) {
            sent += result;
        } else if (errno == EINTR) {
            continue;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            if (esp_timer_get_time() >= deadline) {
                disconnect_device(dev_idx, "Socket send timed out");
                return ESP_ERR_TIMEOUT;
            }
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        } else {
            record_enomem(errno);
            disconnect_device(dev_idx, "Socket send failed");
            return ESP_FAIL;
        }
    }
    bridge::led::indicate_activity(bridge::led::State::tuya);
    return ESP_OK;
}

void apply_tuya_dps(uint16_t dev_idx, cJSON *dps)
{
    cJSON *dp = nullptr;
    cJSON_ArrayForEach(dp, dps) {
        const char *dp_key = dp->string;
        if (!dp_key) {
            continue;
        }

        char *end = nullptr;
        unsigned long dp_id = strtoul(dp_key, &end, 10);
        if (!end || *end != '\0') {
            continue;
        }

        const tuya_device_t &device = tuya_devs[dev_idx];
        if (!device.profile[0] && device.dp_count > 0 && device.dp_id[0] == dp_id &&
            (device.type[0] == '\0' || strcmp(device.type, "onoff") == 0 ||
             strcmp(device.type, "outlet") == 0) &&
            cJSON_IsBool(dp)) {
            set_power_state(dev_idx, cJSON_IsTrue(dp) ? tuya_power_state::on
                                                      : tuya_power_state::off);
        }

        for (uint16_t slot = 0; slot < TUYA_DPS_PER_DEVICE; ++slot) {
            if (device.dp_id[slot] != dp_id ||
                (!device.profile[0] && device.matter_ep[slot] == 0)) continue;
            esp_matter_attr_val_t value{};
            if (cJSON_IsBool(dp)) {
                value.type = ESP_MATTER_VAL_TYPE_BOOLEAN;
                value.val.b = cJSON_IsTrue(dp);
            } else if (cJSON_IsNumber(dp)) {
                value.type = ESP_MATTER_VAL_TYPE_INT32;
                value.val.i32 = dp->valueint;
            } else {
                continue;
            }

            route_tuya_dp(dev_idx, static_cast<uint16_t>(dp_id), value);
            break;
        }
    }
}

void process_tuya_received(uint16_t dev_idx,
                           const std::vector<uint8_t> &frame)
{
    tuya_device_t &device = tuya_devs[dev_idx];
    if (!device.codec) {
        return;
    }

    tuya::DecodedFrame decoded = device.codec->decode(frame);
    if (!decoded.ok) {
        ESP_LOGW(kTag,
                 "Tuya frame decode failed: size=%u prefix=%02x%02x%02x%02x",
                 static_cast<unsigned>(frame.size()),
                 frame.size() >= 4 ? frame[0] : 0,
                 frame.size() >= 4 ? frame[1] : 0,
                 frame.size() >= 4 ? frame[2] : 0,
                 frame.size() >= 4 ? frame[3] : 0);
        set_device_error(dev_idx, "Invalid encrypted frame");
        return;
    }
    bridge::led::indicate_activity(bridge::led::State::tuya);
    ESP_LOGI(kTag,
             "Tuya frame decoded: command=0x%02lx payload=%u",
             static_cast<unsigned long>(decoded.command),
             static_cast<unsigned>(decoded.payload.size()));

    if (!device.session_ready &&
        device.version != tuya_protocol_version::V33 &&
        decoded.command == tuya::CMD_SESS_KEY_NEG_RESP) {
        ESP_LOGI(kTag,
                 "Tuya session response: command=0x%02lx payload=%u",
                 static_cast<unsigned long>(decoded.command),
                 static_cast<unsigned>(decoded.payload.size()));
        std::vector<uint8_t> finish;
        device.sequence++;
        if (decoded.retcode == 0 &&
            device.codec->finish_session(decoded.payload,
                                          device.sequence,
                                          finish) &&
            device.codec->is_session_ready()) {
            if (send_tuya_frame(dev_idx, finish) != ESP_OK) {
                return;
            }
            device.session_ready = true;
            record_device_response(dev_idx);
            set_device_error(dev_idx, "");
            ESP_LOGI(kTag, "Tuya session negotiated successfully for %s",
                     device.ip);

            std::vector<uint8_t> query = device.codec->encode(
                tuya::CMD_DP_QUERY_NEW, "{}", ++device.sequence);
            send_tuya_frame(dev_idx, query);
        } else {
            set_device_error(dev_idx, "Session key rejected");
            ESP_LOGW(kTag, "Tuya session negotiation failed for %s", device.ip);
        }
        return;
    }

    if (decoded.retcode != 0) {
        set_device_error(dev_idx, "Tuya command rejected");
        ESP_LOGW(kTag, "Tuya command 0x%02lx rejected: %lu",
                 static_cast<unsigned long>(decoded.command),
                 static_cast<unsigned long>(decoded.retcode));
        return;
    }

    if (device.session_ready) record_device_response(dev_idx);

    cJSON *root = cJSON_Parse(decoded.payload.c_str());
    if (!root) {
        return;
    }

    cJSON *dps = cJSON_GetObjectItem(root, "dps");
    if (!cJSON_IsObject(dps)) {
        cJSON *data = cJSON_GetObjectItem(root, "data");
        dps = cJSON_IsObject(data) ? cJSON_GetObjectItem(data, "dps") : nullptr;
    }
    if (dps && cJSON_IsObject(dps)) {
        set_device_error(dev_idx, "");
        ESP_LOGI(kTag,
                 "Tuya DP update from %s: %s",
                 tuya_devs[dev_idx].ip,
                 decoded.payload.c_str());
        apply_tuya_dps(dev_idx, dps);
    }

    cJSON_Delete(root);
}

void process_tuya_rx(uint16_t dev_idx,
                     const uint8_t *data,
                     size_t length)
{
    tuya_device_t &device = tuya_devs[dev_idx];
    ESP_LOGI(kTag,
             "Tuya RX: device=%u bytes=%u prefix=%02x%02x%02x%02x",
             dev_idx,
             static_cast<unsigned>(length),
             length >= 4 ? data[0] : 0,
             length >= 4 ? data[1] : 0,
             length >= 4 ? data[2] : 0,
             length >= 4 ? data[3] : 0);
    if (length > sizeof(device.rx_buffer) - device.rx_length) {
        device.rx_length = 0;
        set_device_error(dev_idx, "RX buffer overflow");
        return;
    }

    memcpy(device.rx_buffer + device.rx_length, data, length);
    device.rx_length += length;

    std::vector<uint8_t> buffer(device.rx_buffer, device.rx_buffer + device.rx_length);
    size_t offset = 0;
    std::vector<uint8_t> frame;
    while (offset < buffer.size()) {
        size_t consumed = 0;
        const bool found = tuya::extract_frame(buffer.data() + offset, buffer.size() - offset,
                                               consumed, frame);
        offset += consumed;
        if (!found) break;
        process_tuya_received(dev_idx, frame);
    }

    device.rx_length = buffer.size() - offset;
    if (device.rx_length != 0) {
        memcpy(device.rx_buffer, buffer.data() + offset, device.rx_length);
    }
}

void tuya_select_task(void *)
{
    fd_set read_set;
    fd_set error_set;
    while (true) {
        FD_ZERO(&read_set);
        FD_ZERO(&error_set);
        int max_fd = -1;
        struct SocketSnapshot {
            int fd = -1;
            uint32_t generation = 0;
        } sockets[TUYA_DEVICE_COUNT];

        for (uint16_t i = 0; i < TUYA_DEVICE_COUNT; ++i) {
            auto lock = device_gates[i].try_acquire();
            if (!lock.owns_lock()) continue;
            int fd = tuya_devs[i].socket_fd;
            sockets[i] = {fd, device_gates[i].generation()};
            if (fd >= 0) {
                FD_SET(fd, &read_set);
                FD_SET(fd, &error_set);
                max_fd = std::max(max_fd, fd);
            }

        }

        timeval timeout {
            .tv_sec = 0,
            .tv_usec = kSelectTimeoutMs * 1000,
        };

        int ready = select(max_fd + 1, &read_set, nullptr, &error_set, &timeout);
        if (ready < 0) {
            record_enomem(errno);
            ESP_LOGW(kTag, "select() error: errno=%d", errno);
            vTaskDelay(pdMS_TO_TICKS(kSelectTimeoutMs) ? pdMS_TO_TICKS(kSelectTimeoutMs) : 1);
        } else if (ready > 0) {
            for (uint16_t i = 0; i < TUYA_DEVICE_COUNT; ++i) {
                int fd = sockets[i].fd;
                if (fd < 0) {
                    continue;
                }
                auto lock = device_gates[i].try_acquire();
                if (!lock.owns_lock() || tuya_devs[i].socket_fd != fd ||
                    device_gates[i].generation() != sockets[i].generation) continue;

                if (FD_ISSET(fd, &error_set)) {
                    disconnect_device(i, "Socket error");
                    continue;
                }

                if (FD_ISSET(fd, &read_set)) {
                    uint8_t buffer[1024];
                    ssize_t length = recv(fd, buffer, sizeof(buffer), 0);
                    if (length > 0) {
                        process_tuya_rx(i, buffer, static_cast<size_t>(length));
                    } else if (length == 0) {
                        disconnect_device(i, "Connection closed");
                    } else if (errno != EAGAIN && errno != EWOULDBLOCK) {
                        record_enomem(errno);
                        disconnect_device(i, "Socket receive failed");
                    }
                }
            }
        }

        for (uint16_t i = 0; i < TUYA_DEVICE_COUNT; ++i) {
            auto lock = device_gates[i].try_acquire();
            if (!lock.owns_lock()) continue;
            tuya_device_t &device = tuya_devs[i];
            if (device.socket_fd < 0) continue;
            int64_t now = esp_timer_get_time();
            portENTER_CRITICAL(&liveness_lock);
            TuyaLiveness::Action action = liveness[i].poll(now);
            if (action == TuyaLiveness::Action::probe) liveness[i].probed(now);
            portEXIT_CRITICAL(&liveness_lock);
            if (action == TuyaLiveness::Action::timeout) {
                disconnect_device(i, "Device response timeout");
            } else if (action == TuyaLiveness::Action::probe &&
                       device.codec && device.session_ready) {
                std::vector<uint8_t> frame = device.codec->encode(
                    device.version == tuya_protocol_version::V33
                        ? tuya::CMD_DP_QUERY : tuya::CMD_DP_QUERY_NEW,
                    "{}", ++device.sequence);
                send_tuya_frame(i, frame);
            }
        }
    }
}

void tuya_reconnect_task(void *)
{
    // Keep this task idle until receive-task creation succeeds.
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    while (true) {
        for (uint16_t i = 0; i < TUYA_DEVICE_COUNT; ++i) {
            auto lock = device_gates[i].try_acquire();
            if (!lock.owns_lock()) continue;
            if (!persistence_uncertain[i] && tuya_devs[i].dev_id[0] != '\0' &&
                tuya_devs[i].socket_fd < 0) {
                connect_device(i, true);
            }
        }

        portENTER_CRITICAL(&reconnect_lock);
        const bool jitter_limited = reconnect_policy.mode() == Reconnect::Mode::jitter_limited;
        portEXIT_CRITICAL(&reconnect_lock);
        vTaskDelay(pdMS_TO_TICKS(jitter_limited ? 100 : kReconnectDelayMs));
    }
}

void bridge_diagnostics_task(void *)
{
    bool collecting = false;
    int64_t started = 0;
    uint32_t generation = 0;
    uint32_t samples = 0;
    size_t sram_min = std::numeric_limits<size_t>::max();
    size_t sram_max_block = std::numeric_limits<size_t>::max();
    NetworkCounters initial{};
    while (true) {
        if (esp_log_level_get(kDiagnosticsTag) < ESP_LOG_DEBUG) {
            collecting = false;
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        NetworkCounters current;
        Reconnect::Mode mode;
        uint32_t current_generation;
        portENTER_CRITICAL(&reconnect_lock);
        current = network_counters;
        mode = reconnect_policy.mode();
        current_generation = reconnect_policy.generation();
        portEXIT_CRITICAL(&reconnect_lock);
        const int64_t now = esp_timer_get_time();
        if (!collecting || current_generation != generation) {
            collecting = true;
            started = now;
            generation = current_generation;
            initial = current;
            samples = 0;
            sram_min = std::numeric_limits<size_t>::max();
            sram_max_block = std::numeric_limits<size_t>::max();
        }

        constexpr uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
        const size_t free_sram = heap_caps_get_free_size(caps);
        const size_t largest_block = heap_caps_get_largest_free_block(caps);
        sram_min = std::min(sram_min, free_sram);
        sram_max_block = std::min(sram_max_block, largest_block);
        ++samples;
        if (now - started >= 10000000) {
            ESP_LOGD(kDiagnosticsTag,
                     "policy=%s window_ms=%" PRId64 " active=%" PRIu32
                     " attempts=%" PRIu32 " reconnects=%" PRIu32 " successes=%" PRIu32
                     " enomem=%" PRIu32 " sram_min=%u sram_max_block=%u samples=%" PRIu32,
                     mode == Reconnect::Mode::baseline ? "baseline" : "jitter_limited",
                     (now - started) / 1000, current.active,
                     current.attempts - initial.attempts, current.reconnects - initial.reconnects,
                     current.successes - initial.successes, current.enomem - initial.enomem,
                     static_cast<unsigned>(sram_min), static_cast<unsigned>(sram_max_block), samples);
            started = now;
            initial = current;
            sram_min = free_sram;
            sram_max_block = largest_block;
            samples = 1;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

class CoverDelegate : public WindowCovering::Delegate {
public:
    CHIP_ERROR HandleMovement(WindowCovering::WindowCoveringType type) override
    {
        if (type != WindowCovering::WindowCoveringType::Lift) return CHIP_ERROR_UNSUPPORTED_CHIP_FEATURE;
        chip::app::DataModel::Nullable<chip::Percent100ths> target;
        if (WindowCovering::Attributes::TargetPositionLiftPercent100ths::Get(mEndpoint, target) !=
                chip::Protocols::InteractionModel::Status::Success || target.IsNull()) {
            return CHIP_ERROR_INCORRECT_STATE;
        }
        const uint16_t target_value = target.Value();
        if (target_value > 10000) return CHIP_ERROR_INVALID_ARGUMENT;
        const ep_map_t mapping = tuya_bridge_lookup_endpoint(mEndpoint);
        if (mapping.dev_idx == 0xffff || !tuya_devs) return CHIP_ERROR_INCORRECT_STATE;
        auto lock = device_gates[mapping.dev_idx].try_acquire();
        if (!lock.owns_lock() ||
            tuya_devs[mapping.dev_idx].matter_ep[mapping.dp_slot] != mEndpoint)
            return CHIP_ERROR_INCORRECT_STATE;
        const auto *profile = device_profile(tuya_devs[mapping.dev_idx]);
        const auto *motion = profile ? bridge::profiles::find_command_role(
                                           *profile, bridge::profiles::Role::motion) : nullptr;
        if (motion && (target_value == 0 || target_value == 10000)) {
            char open[] = "open";
            char close[] = "close";
            char *command = target_value == 0 ? open : close;
            return tuya_bridge_send_dp(mapping.dev_idx, motion->dp,
                                       esp_matter_char_str(command, strlen(command))) == ESP_OK
                       ? CHIP_NO_ERROR : CHIP_ERROR_INTERNAL;
        }
        const uint8_t percent = static_cast<uint8_t>((target_value + 50) / 100);
        const auto value = esp_matter_uint8(percent);
        return tuya_bridge_send_attribute(mEndpoint, WindowCovering::Id,
                                         WindowCovering::Attributes::TargetPositionLiftPercent100ths::Id,
                                         value) == ESP_OK ? CHIP_NO_ERROR : CHIP_ERROR_INTERNAL;
    }

    CHIP_ERROR HandleStopMotion() override
    {
        const ep_map_t mapping = tuya_bridge_lookup_endpoint(mEndpoint);
        if (mapping.dev_idx == 0xffff || !tuya_devs) return CHIP_ERROR_INCORRECT_STATE;
        auto lock = device_gates[mapping.dev_idx].try_acquire();
        if (!lock.owns_lock() ||
            tuya_devs[mapping.dev_idx].matter_ep[mapping.dp_slot] != mEndpoint)
            return CHIP_ERROR_INCORRECT_STATE;
        const auto *profile = device_profile(tuya_devs[mapping.dev_idx]);
        const auto *motion = profile ? bridge::profiles::find_command_role(
                                           *profile, bridge::profiles::Role::motion) : nullptr;
        if (!motion) {
            ESP_LOGW(kTag, "Stop is not mapped for cover endpoint %u", mEndpoint);
            return CHIP_ERROR_UNSUPPORTED_CHIP_FEATURE;
        }
        char stop[] = "stop";
        return tuya_bridge_send_dp(mapping.dev_idx, motion->dp,
                                   esp_matter_char_str(stop, strlen(stop))) == ESP_OK
                   ? CHIP_NO_ERROR : CHIP_ERROR_INTERNAL;
    }
};

CoverDelegate cover_delegates[TUYA_DEVICE_COUNT][TUYA_DPS_PER_DEVICE];

esp_err_t create_device_matter_endpoints(esp_matter::node_t *node, uint16_t dev_idx)
{
    if (!node || !matter_aggregator || dev_idx >= TUYA_DEVICE_COUNT) return ESP_ERR_INVALID_ARG;
    if (tuya_devs[dev_idx].dev_id[0] == '\0') return ESP_OK;

    const uint16_t endpoint_count = tuya_devs[dev_idx].profile[0] ? 1 : tuya_devs[dev_idx].dp_count;
    for (uint16_t slot = 0; slot < endpoint_count; ++slot) {
        tuya_device_t &device = tuya_devs[dev_idx];
        if (device.matter_ep[slot] && endpoint::get(node, device.matter_ep[slot])) {
            set_endpoint_route(dev_idx, slot, device.matter_ep[slot], device.dp_id[slot]);
            continue;
        }

        uint16_t saved_endpoint_id = saved_matter_ep[dev_idx][slot];
        bridged_node::config_t bridge_config;
        bridge_config.bridged_device_basic_information.reachable =
            tuya_bridge_is_reachable(dev_idx);
        char *unique_id = bridge_config.bridged_device_basic_information.unique_id;
        size_t id_length = strlcpy(unique_id, device.dev_id,
                                   sizeof(bridge_config.bridged_device_basic_information.unique_id) - 1);
        unique_id[id_length] = static_cast<char>('0' + slot);
        unique_id[id_length + 1] = '\0';
        endpoint_t *endpoint = saved_endpoint_id
            ? bridged_node::resume(node, &bridge_config, ENDPOINT_FLAG_BRIDGE,
                                   saved_endpoint_id, nullptr)
            : bridged_node::create(node, &bridge_config, ENDPOINT_FLAG_BRIDGE, nullptr);
        if (!endpoint) {
            ESP_LOGE(kTag, "Failed to create or resume endpoint for device %u DP slot %u", dev_idx, slot);
            return ESP_FAIL;
        }

        esp_err_t err;
        if (strcmp(device.type, "outlet") == 0) {
            on_off_plug_in_unit::config_t config;
            err = on_off_plug_in_unit::add(endpoint, &config);
        } else if (strcmp(device.type, "dimmable") == 0 ||
                   (device.profile[0] && strcmp(device.type, "rgb") == 0)) {
            dimmable_light::config_t config;
            err = dimmable_light::add(endpoint, &config);
        } else if (strcmp(device.type, "rgb") == 0) {
            extended_color_light::config_t config;
            err = extended_color_light::add(endpoint, &config);
        } else if (strcmp(device.type, "cover") == 0) {
            window_covering::config_t config;
            config.window_covering.feature_flags =
                cluster::window_covering::feature::lift::get_id() |
                cluster::window_covering::feature::position_aware_lift::get_id();
            cover_delegates[dev_idx][slot].SetEndpoint(endpoint::get_id(endpoint));
            config.window_covering.delegate = &cover_delegates[dev_idx][slot];
            err = window_covering::add(endpoint, &config);
            if (err == ESP_OK && !cluster::get(endpoint, WindowCovering::Id)) err = ESP_FAIL;
        } else if (strcmp(device.type, "sensor") == 0) {
            contact_sensor::config_t config;
            err = contact_sensor::add(endpoint, &config);
        } else {
            on_off_light::config_t config;
            err = on_off_light::add(endpoint, &config);
        }
        if (err == ESP_OK) {
            cluster_t *basic = cluster::get(endpoint, BridgedDeviceBasicInformation::Id);
            if (!basic || !cluster::bridged_device_basic_information::attribute::create_node_label(
                              basic, device.name, strlen(device.name))) {
                err = ESP_FAIL;
            }
        }
        if (err == ESP_OK) {
            err = endpoint::set_parent_endpoint(endpoint, matter_aggregator);
        }
        uint16_t endpoint_id = endpoint::get_id(endpoint);
        if (err == ESP_OK && !saved_endpoint_id) {
            err = save_device_endpoint(dev_idx, slot, endpoint_id);
            if (err == ESP_OK) {
                saved_matter_ep[dev_idx][slot] = endpoint_id;
            }
        }
        if (err == ESP_OK) {
            device.matter_ep[slot] = endpoint_id;
            set_endpoint_route(dev_idx, slot, endpoint_id, device.dp_id[slot]);
            err = endpoint::enable(endpoint);
        }
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "Failed to publish endpoint for device %u DP slot %u: %s",
                     dev_idx, slot, esp_err_to_name(err));
            esp_err_t destroy_err = endpoint::destroy(node, endpoint);
            if (destroy_err != ESP_OK) {
                ESP_LOGE(kTag, "Failed to remove incomplete endpoint %u: %s",
                         endpoint_id, esp_err_to_name(destroy_err));
            } else {
                device.matter_ep[slot] = 0;
                set_endpoint_route(dev_idx, slot, 0, 0);
            }
            return err;
        }
    }

    return ESP_OK;
}

esp_err_t sync_device_matter_name(uint16_t dev_idx)
{
    tuya_device_t &device = tuya_devs[dev_idx];
    esp_matter_attr_val_t label = esp_matter_char_str(device.name, strlen(device.name));
    const uint16_t endpoint_count = device.profile[0] ? 1 : device.dp_count;
    for (uint16_t slot = 0; slot < endpoint_count; ++slot) {
        uint16_t endpoint_id = device.matter_ep[slot];
        if (endpoint_id == 0) {
            ESP_LOGE(kTag, "Missing Matter endpoint for device %u DP slot %u", dev_idx, slot);
            return ESP_ERR_INVALID_STATE;
        }
        esp_err_t err = esp_matter::attribute::report(
            endpoint_id, BridgedDeviceBasicInformation::Id,
            BridgedDeviceBasicInformation::Attributes::NodeLabel::Id, &label);
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "Failed to update Matter name for device %u endpoint %u: %s",
                     dev_idx, endpoint_id, esp_err_to_name(err));
            return err;
        }
    }
    return ESP_OK;
}

esp_err_t create_matter_endpoints(esp_matter::node_t *node, bool require_all)
{
    return bridge::restore_matter_endpoints(TUYA_DEVICE_COUNT, require_all, [&](uint16_t dev_idx) {
        tuya_devs[dev_idx].socket_fd = -1;
        esp_err_t err = create_device_matter_endpoints(node, dev_idx);
        if (err == ESP_OK && tuya_devs[dev_idx].dev_id[0] != '\0') {
            err = sync_device_matter_name(dev_idx);
        }
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "Failed to restore Matter endpoints for device %u: %s",
                     dev_idx, esp_err_to_name(err));
            persistence_uncertain[dev_idx] = true;
            set_device_error(dev_idx, "Matter endpoint error");
        }
        return err;
    });
}

} // namespace

esp_err_t tuya_bridge_init(esp_matter::node_t *node, esp_matter::endpoint_t *aggregator,
                           bool require_restored_endpoints)
{
    std::string profile_error;
    if (!bridge::profiles::parse(reinterpret_cast<const char *>(profiles_json_start),
                                 device_profiles, profile_error)) {
        ESP_LOGE(kTag, "Invalid DP profiles: %s", profile_error.c_str());
        return ESP_ERR_INVALID_STATE;
    }
    matter_node = node;
    matter_aggregator = aggregator;
    tuya_devs = static_cast<tuya_device_t *>(
        heap_caps_malloc(sizeof(tuya_device_t) * TUYA_DEVICE_COUNT, MALLOC_CAP_SPIRAM));
    if (!tuya_devs) {
        ESP_LOGE(kTag, "Failed to allocate Tuya routing tables in PSRAM");
        return ESP_ERR_NO_MEM;
    }

    memset(tuya_devs, 0, sizeof(tuya_device_t) * TUYA_DEVICE_COUNT);
    for (uint16_t i = 0; i < TUYA_DEVICE_COUNT; ++i) {
        tuya_devs[i].socket_fd = -1;
        tuya_devs[i].version = tuya_protocol_version::V33;
        const esp_err_t load_err = load_device(i);
        if (load_err == ESP_OK && tuya_devs[i].dev_id[0]) ++configured_devices;
        if (load_err == ESP_OK && tuya_devs[i].profile[0]) {
            const auto *profile = device_profile(tuya_devs[i]);
            bool matches = profile && strcmp(profile->type, tuya_devs[i].type) == 0 &&
                           profile->count == tuya_devs[i].dp_count;
            for (uint8_t slot = 0; matches && slot < profile->count; ++slot) {
                matches = tuya_devs[i].dp_id[slot] == profile->mappings[slot].dp;
            }
            if (!matches) {
                ESP_LOGE(kTag, "Saved profile is missing or changed for device %u", i);
                return ESP_ERR_INVALID_STATE;
            }
        } else if (load_err != ESP_OK && load_err != ESP_ERR_NVS_NOT_FOUND) {
            ESP_LOGE(kTag, "Failed to load device %u: %s", i, esp_err_to_name(load_err));
            return load_err;
        }
    }

    esp_err_t err = create_matter_endpoints(node, require_restored_endpoints);
    if (err != ESP_OK) {
        return err;
    }

    TaskHandle_t diagnostics_task = nullptr;
    BaseType_t task_result = xTaskCreatePinnedToCore(
        bridge_diagnostics_task, "bridge_diag", 3072, nullptr, 4, &diagnostics_task, 0);
    if (task_result != pdPASS) {
        ESP_LOGE(kDiagnosticsTag, "Failed to create bridge diagnostics task");
        return ESP_ERR_NO_MEM;
    }
    TaskHandle_t reconnect_task = nullptr;
    task_result = xTaskCreatePinnedToCore(
        tuya_reconnect_task, "tuya_reconnect", 8192, nullptr, 5, &reconnect_task, 0);
    if (task_result != pdPASS) {
        ESP_LOGE(kTag, "Failed to create Tuya reconnect task");
        vTaskDelete(diagnostics_task);
        return ESP_ERR_NO_MEM;
    }

    task_result = xTaskCreatePinnedToCore(
        tuya_select_task,
        "tuya_select",
        8192,
        nullptr,
        5,
        nullptr,
        0);

    if (task_result != pdPASS) {
        ESP_LOGE(kTag, "Failed to create Tuya receive task");
        vTaskDelete(reconnect_task);
        vTaskDelete(diagnostics_task);
        return ESP_ERR_NO_MEM;
    }
    xTaskNotifyGive(reconnect_task);
    return ESP_OK;
}

esp_err_t tuya_bridge_set_device(
    uint16_t dev_idx,
    const char *ip,
    const char *dev_id,
    const char *local_key,
    tuya_protocol_version version,
    const char *name,
    const char *type,
    uint16_t dp_count,
    const uint16_t *dp_ids,
    const char *profile_id,
    DeviceChangeRecovery &recovery)
{
    recovery = DeviceChangeRecovery::none;
    if (dev_idx >= TUYA_DEVICE_COUNT || !tuya_devs || !valid_device_ipv4(ip) || !dev_id || !local_key) {
        return ESP_ERR_INVALID_ARG;
    }

    auto lock = device_gates[dev_idx].try_acquire();
    if (!lock.owns_lock()) {
        ESP_LOGW(kTag, "Device %u is busy; edit rejected", dev_idx);
        return ESP_ERR_INVALID_STATE;
    }
    if (persistence_uncertain[dev_idx]) {
        recovery = DeviceChangeRecovery::restart_required;
        return ESP_ERR_INVALID_STATE;
    }
    tuya_device_t &device = tuya_devs[dev_idx];
    const char *new_profile_id = profile_id ? profile_id : "";
    const auto *profile = new_profile_id[0] ? bridge::profiles::find(device_profiles, new_profile_id) : nullptr;
    if (new_profile_id[0] && !profile) return ESP_ERR_INVALID_ARG;
    if (device.dev_id[0] && strcmp(device.profile, new_profile_id) != 0) {
        return ESP_ERR_INVALID_STATE;
    }
    const char *new_type = profile ? profile->type : (type ? type : "onoff");
    if (profile) dp_count = profile->count;
    DeviceConfig pending;
    strlcpy(pending.ip, ip, sizeof(pending.ip));
    strlcpy(pending.dev_id, dev_id, sizeof(pending.dev_id));
    strlcpy(pending.local_key, local_key, sizeof(pending.local_key));
    pending.version = version;
    strlcpy(pending.name, name ? name : dev_id, sizeof(pending.name));
    strlcpy(pending.type, new_type, sizeof(pending.type));
    strlcpy(pending.profile, new_profile_id, sizeof(pending.profile));
    pending.dp_count = dp_count == 0 ? 1 : std::min(dp_count, TUYA_DPS_PER_DEVICE);
    for (uint16_t slot = 0; slot < TUYA_DPS_PER_DEVICE; ++slot) {
        uint16_t dp_id = profile && slot < profile->count ? profile->mappings[slot].dp :
                         dp_ids && slot < pending.dp_count
                             ? dp_ids[slot]
                             : slot + 1;
        pending.dp_id[slot] = dp_id == 0 ? static_cast<uint16_t>(slot + 1) : dp_id;
    }

    DeviceRecord previous;
    if (device.dev_id[0]) {
        esp_err_t previous_err = make_device_record(dev_idx, device_config(device), previous);
        if (previous_err != ESP_OK) return previous_err;
    }
    DeviceRecord record;
    esp_err_t err = make_device_record(dev_idx, pending, record);
    if (err != ESP_OK) return err;
    return apply_device_change(recovery, [&]() {
        esp_err_t save_err = save_device(dev_idx, record);
        if (save_err != ESP_OK) {
            ESP_LOGE(kTag, "Failed to save device %u: %s", dev_idx, esp_err_to_name(save_err));
        }
        return save_err;
    }, [&]() -> esp_err_t {
        if (device.dev_id[0] != '\0' &&
            (strcmp(device.type[0] ? device.type : "onoff", pending.type) != 0 ||
             device.dp_count != pending.dp_count)) {
            endpoints_need_rebuild[dev_idx] = true;
        }
        disconnect_device(dev_idx, nullptr);
        delete device.codec;
        device.codec = nullptr;
        if (!device.dev_id[0]) ++configured_devices;
        set_power_state(dev_idx, tuya_power_state::unknown);
        apply_device_config(device, pending);

        if (endpoints_need_rebuild[dev_idx]) {
            for (uint16_t slot = 0; slot < TUYA_DPS_PER_DEVICE; ++slot) {
                uint16_t endpoint_id = device.matter_ep[slot];
                if (!endpoint_id) continue;
                endpoint_t *endpoint = endpoint::get(matter_node, endpoint_id);
                if (!endpoint) {
                    ESP_LOGE(kTag, "Missing Matter endpoint %u for device %u", endpoint_id, dev_idx);
                    return ESP_ERR_INVALID_STATE;
                }
                err = endpoint::destroy(matter_node, endpoint);
                if (err != ESP_OK) {
                    ESP_LOGE(kTag, "Failed to rebuild endpoint %u for device %u: %s",
                             endpoint_id, dev_idx, esp_err_to_name(err));
                    return err;
                }
                device.matter_ep[slot] = 0;
                set_endpoint_route(dev_idx, slot, 0, 0);
            }
        }

        err = create_device_matter_endpoints(matter_node, dev_idx);
        if (err != ESP_OK) {
            return err;
        }
        endpoints_need_rebuild[dev_idx] = false;

        err = connect_device(dev_idx, false);
        if (err != ESP_OK) {
            ESP_LOGW(kTag, "Device %u saved but not connected: %s",
                     dev_idx, esp_err_to_name(err));
        }
        return sync_device_matter_name(dev_idx);
    }, [&]() {
        return restore_device_record(dev_idx, previous);
    }, [&](DeviceChangeRecovery state) {
        quarantine_device_change(dev_idx, state);
    });
}

esp_err_t tuya_bridge_send_dp(
    uint16_t dev_idx,
    uint16_t dp_id,
    const esp_matter_attr_val_t &value)
{
    if (dev_idx >= TUYA_DEVICE_COUNT || !tuya_devs) {
        return ESP_ERR_INVALID_ARG;
    }

    auto lock = device_gates[dev_idx].try_acquire();
    if (!lock.owns_lock()) {
        ESP_LOGW(kTag, "Device %u is busy; command rejected", dev_idx);
        return ESP_ERR_INVALID_STATE;
    }
    if (persistence_uncertain[dev_idx]) return ESP_ERR_INVALID_STATE;
    tuya_device_t &device = tuya_devs[dev_idx];
    ESP_LOGI(kTag,
             "Sending Matter->Tuya DP: device=%u dp=%u type=%u value=%u",
             dev_idx,
             dp_id,
             static_cast<unsigned>(value.type),
             value.type == ESP_MATTER_VAL_TYPE_BOOLEAN
                 ? static_cast<unsigned>(value.val.b)
                 : 0);
    if (!device.codec || device.socket_fd < 0) {
        set_device_error(dev_idx, "Device not connected");
        return ESP_ERR_INVALID_STATE;
    }
    if (!device.session_ready) {
        if (device.last_error[0] == '\0') {
            set_device_error(dev_idx, "Session not ready");
        }
        return ESP_ERR_INVALID_STATE;
    }

    cJSON *root = cJSON_CreateObject();
    cJSON *dps = cJSON_CreateObject();
    char dp_key[8];
    snprintf(dp_key, sizeof(dp_key), "%u", dp_id);

    if (value.type == ESP_MATTER_VAL_TYPE_BOOLEAN ||
        value.type == ESP_MATTER_VAL_TYPE_NULLABLE_BOOLEAN) {
        cJSON_AddBoolToObject(dps, dp_key, value.val.b);
    } else if (value.get_base_type() == ESP_MATTER_VAL_TYPE_INT32) {
        cJSON_AddNumberToObject(dps, dp_key, value.val.i32);
    } else if (value.get_base_type() == ESP_MATTER_VAL_TYPE_INT16) {
        cJSON_AddNumberToObject(dps, dp_key, value.val.i16);
    } else if (value.get_base_type() == ESP_MATTER_VAL_TYPE_INT8) {
        cJSON_AddNumberToObject(dps, dp_key, value.val.i8);
    } else if (value.get_base_type() == ESP_MATTER_VAL_TYPE_UINT32) {
        cJSON_AddNumberToObject(dps, dp_key, value.val.u32);
    } else if (value.get_base_type() == ESP_MATTER_VAL_TYPE_UINT16) {
        cJSON_AddNumberToObject(dps, dp_key, value.val.u16);
    } else if (value.get_base_type() == ESP_MATTER_VAL_TYPE_UINT8) {
        cJSON_AddNumberToObject(dps, dp_key, value.val.u8);
    } else if (value.type == ESP_MATTER_VAL_TYPE_CHAR_STRING && value.val.a.b) {
        const std::string text(reinterpret_cast<const char *>(value.val.a.b), value.val.a.s);
        cJSON_AddStringToObject(dps, dp_key, text.c_str());
    } else {
        cJSON_Delete(root);
        return ESP_ERR_INVALID_ARG;
    }

    if (device.version != tuya_protocol_version::V33) {
        cJSON_AddNumberToObject(root, "protocol", 5);
        cJSON_AddNumberToObject(
            root, "t",
            static_cast<double>(time(nullptr)));
        cJSON *data = cJSON_CreateObject();
        cJSON_AddItemToObject(data, "dps", dps);
        cJSON_AddItemToObject(root, "data", data);
    } else {
        cJSON_AddItemToObject(root, "dps", dps);
        cJSON_AddStringToObject(root, "gwId",
                                device.dev_id[0] ? device.dev_id : "");
        cJSON_AddStringToObject(root, "devId",
                                device.dev_id[0] ? device.dev_id : "");
        cJSON_AddStringToObject(root, "uid",
                                device.dev_id[0] ? device.dev_id : "");
        cJSON_AddNumberToObject(
            root, "t",
            static_cast<double>(time(nullptr)));
    }
    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json) {
        return ESP_ERR_NO_MEM;
    }

    std::vector<uint8_t> frame = device.codec->encode(
        device.version == tuya_protocol_version::V33
            ? tuya::CMD_CONTROL : tuya::CMD_CONTROL_NEW,
        json,
        ++device.sequence);
    cJSON_free(json);

    esp_err_t err = send_tuya_frame(dev_idx, frame);
    if (err == ESP_OK) {
        set_device_error(dev_idx, "");
    }
    return err;
}

ep_map_t tuya_bridge_lookup_endpoint(uint16_t endpoint_id)
{
    if (!tuya_devs || endpoint_id == 0 || endpoint_id == UINT16_MAX) {
        return ep_map_t {0xffff, 0xff, 0};
    }
    ep_map_t result{0xffff, 0xff, 0};
    portENTER_CRITICAL(&endpoint_lock);
    for (uint16_t dev_idx = 0; dev_idx < TUYA_DEVICE_COUNT && result.dev_idx == 0xffff; ++dev_idx) {
        for (uint16_t slot = 0; slot < TUYA_DPS_PER_DEVICE; ++slot) {
            const auto &route = endpoint_routes[dev_idx][slot];
            if (route.endpoint == endpoint_id) {
                result = {dev_idx, static_cast<uint8_t>(slot), route.dp};
                break;
            }
        }
    }
    portEXIT_CRITICAL(&endpoint_lock);
    return result;
}

const std::vector<bridge::profiles::Profile> &tuya_bridge_profiles()
{
    return device_profiles;
}

uint16_t tuya_bridge_power_dp(uint16_t dev_idx)
{
    if (!tuya_devs || dev_idx >= TUYA_DEVICE_COUNT) return 0;
    auto lock = device_gates[dev_idx].try_acquire();
    if (!lock.owns_lock()) {
        ESP_LOGW(kTag, "Device %u is busy; power DP unavailable", dev_idx);
        return 0;
    }
    if (persistence_uncertain[dev_idx]) return 0;
    const tuya_device_t &device = tuya_devs[dev_idx];
    if (!device.profile[0]) return device.dp_count ? device.dp_id[0] : 0;
    const auto *profile = device_profile(device);
    const auto *mapping = profile ? bridge::profiles::find_command_role(*profile, bridge::profiles::Role::onoff) : nullptr;
    return mapping ? mapping->dp : 0;
}

esp_err_t tuya_bridge_send_power(uint16_t dev_idx, bool on)
{
    if (!tuya_devs || dev_idx >= TUYA_DEVICE_COUNT) return ESP_ERR_INVALID_ARG;
    auto lock = device_gates[dev_idx].try_acquire();
    if (!lock.owns_lock()) {
        ESP_LOGW(kTag, "Device %u is busy; power command rejected", dev_idx);
        return ESP_ERR_INVALID_STATE;
    }
    const uint16_t dp = tuya_bridge_power_dp(dev_idx);
    if (!dp) return ESP_ERR_NOT_SUPPORTED;
    const tuya_device_t &device = tuya_devs[dev_idx];
    if (device.profile[0]) {
        const auto *profile = device_profile(device);
        const auto *mapping = bridge::profiles::find_command_role(*profile, bridge::profiles::Role::onoff);
        on = on != mapping->invert;
    }
    return tuya_bridge_send_dp(dev_idx, dp, esp_matter_bool(on));
}

esp_err_t tuya_bridge_send_attribute(uint16_t endpoint_id, uint32_t cluster_id,
                                     uint32_t attribute_id, const esp_matter_attr_val_t &value)
{
    const ep_map_t endpoint = tuya_bridge_lookup_endpoint(endpoint_id);
    if (endpoint.dev_idx == 0xffff || endpoint.dp_slot == 0xff) return ESP_ERR_NOT_FOUND;
    auto lock = device_gates[endpoint.dev_idx].try_acquire();
    if (!lock.owns_lock()) {
        ESP_LOGW(kTag, "Device %u is busy; Matter command rejected", endpoint.dev_idx);
        return ESP_ERR_INVALID_STATE;
    }
    const tuya_device_t &device = tuya_devs[endpoint.dev_idx];
    if (device.matter_ep[endpoint.dp_slot] != endpoint_id ||
        device.dp_id[endpoint.dp_slot] != endpoint.dp_id) return ESP_ERR_INVALID_STATE;
    if (!device.profile[0]) return tuya_bridge_send_dp(endpoint.dev_idx, endpoint.dp_id, value);

    using bridge::profiles::Role;
    Role role;
    if (cluster_id == OnOff::Id && attribute_id == OnOff::Attributes::OnOff::Id) {
        role = Role::onoff;
    } else if (cluster_id == LevelControl::Id &&
               attribute_id == LevelControl::Attributes::CurrentLevel::Id) {
        role = Role::level;
    } else if (cluster_id == WindowCovering::Id &&
               attribute_id == WindowCovering::Attributes::TargetPositionLiftPercent100ths::Id) {
        role = Role::position;
    } else {
        return ESP_ERR_NOT_SUPPORTED;
    }
    const auto *profile = device_profile(device);
    const auto *mapping = profile ? bridge::profiles::find_command_role(*profile, role) : nullptr;
    if (!mapping) return ESP_ERR_NOT_SUPPORTED;
    if (value.is_null()) return ESP_ERR_INVALID_ARG;

    esp_matter_attr_val_t converted{};
    if (role == Role::onoff) {
        if (value.get_base_type() != ESP_MATTER_VAL_TYPE_BOOLEAN) return ESP_ERR_INVALID_ARG;
        converted.type = ESP_MATTER_VAL_TYPE_BOOLEAN;
        converted.val.b = value.val.b != mapping->invert;
    } else {
        if (value.get_base_type() != ESP_MATTER_VAL_TYPE_UINT8) return ESP_ERR_INVALID_ARG;
        converted.type = ESP_MATTER_VAL_TYPE_INT32;
        converted.val.i32 = bridge::profiles::to_tuya(*mapping, value.val.u8);
    }
    return tuya_bridge_send_dp(endpoint.dev_idx, mapping->dp, converted);
}

uint16_t tuya_bridge_device_count(void)
{
    return configured_devices.load();
}

esp_err_t tuya_bridge_get_device(uint16_t dev_idx, tuya_device_snapshot &snapshot)
{
    if (!tuya_devs || dev_idx >= TUYA_DEVICE_COUNT) return ESP_ERR_INVALID_ARG;
    auto lock = device_gates[dev_idx].acquire();
    const auto &device = tuya_devs[dev_idx];
    memcpy(snapshot.name, device.name, sizeof(snapshot.name));
    memcpy(snapshot.ip, device.ip, sizeof(snapshot.ip));
    memcpy(snapshot.dev_id, device.dev_id, sizeof(snapshot.dev_id));
    memcpy(snapshot.local_key, device.local_key, sizeof(snapshot.local_key));
    memcpy(snapshot.type, device.type, sizeof(snapshot.type));
    memcpy(snapshot.profile, device.profile, sizeof(snapshot.profile));
    snapshot.dp_count = device.dp_count;
    snapshot.version = device.version;
    memcpy(snapshot.matter_ep, device.matter_ep, sizeof(snapshot.matter_ep));
    memcpy(snapshot.dp_id, device.dp_id, sizeof(snapshot.dp_id));
    snapshot.session_ready = device.session_ready;
    memcpy(snapshot.last_error, device.last_error, sizeof(snapshot.last_error));
    return ESP_OK;
}

tuya_power_state tuya_bridge_get_power_state(uint16_t dev_idx)
{
    if (dev_idx >= TUYA_DEVICE_COUNT) {
        ESP_LOGW(kTag, "Invalid device index %u", dev_idx);
        return tuya_power_state::unknown;
    }
    portENTER_CRITICAL(&power_state_lock);
    tuya_power_state state = power_states[dev_idx];
    portEXIT_CRITICAL(&power_state_lock);
    return state;
}

bool tuya_bridge_is_reachable(uint16_t dev_idx)
{
    if (dev_idx >= TUYA_DEVICE_COUNT) {
        ESP_LOGW(kTag, "Invalid device index %u", dev_idx);
        return false;
    }
    portENTER_CRITICAL(&power_state_lock);
    bool reachable = reachable_states[dev_idx];
    portEXIT_CRITICAL(&power_state_lock);
    return reachable;
}

tuya_reconnect_mode tuya_bridge_get_reconnect_mode()
{
    portENTER_CRITICAL(&reconnect_lock);
    const auto mode = reconnect_policy.mode();
    portEXIT_CRITICAL(&reconnect_lock);
    return mode == Reconnect::Mode::baseline ? tuya_reconnect_mode::baseline
                                              : tuya_reconnect_mode::jitter_limited;
}

bool tuya_bridge_set_reconnect_mode(tuya_reconnect_mode mode)
{
    if (mode != tuya_reconnect_mode::baseline && mode != tuya_reconnect_mode::jitter_limited) {
        return false;
    }
    portENTER_CRITICAL(&reconnect_lock);
    const bool changed = reconnect_policy.set_mode(
        mode == tuya_reconnect_mode::baseline ? Reconnect::Mode::baseline
                                             : Reconnect::Mode::jitter_limited);
    portEXIT_CRITICAL(&reconnect_lock);
    return changed;
}

esp_err_t tuya_bridge_delete_device(uint16_t dev_idx, DeviceChangeRecovery &recovery)
{
    recovery = DeviceChangeRecovery::none;
    if (dev_idx >= TUYA_DEVICE_COUNT || !tuya_devs) {
        return ESP_ERR_INVALID_ARG;
    }

    auto lock = device_gates[dev_idx].try_acquire();
    if (!lock.owns_lock()) {
        ESP_LOGW(kTag, "Device %u is busy; deletion rejected", dev_idx);
        return ESP_ERR_INVALID_STATE;
    }
    if (persistence_uncertain[dev_idx]) {
        recovery = DeviceChangeRecovery::restart_required;
        return ESP_ERR_INVALID_STATE;
    }
    tuya_device_t &device = tuya_devs[dev_idx];
    DeviceRecord previous;
    if (device.dev_id[0]) {
        esp_err_t err = make_device_record(dev_idx, device_config(device), previous);
        if (err != ESP_OK) return err;
    }
    return apply_device_change(recovery, [&]() -> esp_err_t {
        nvs_handle_t handle;
        esp_err_t err = nvs_open(kNvsNamespace, NVS_READWRITE, &handle);
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "Failed to open NVS for device %u deletion: %s",
                     dev_idx, esp_err_to_name(err));
            return err;
        }
        const DeviceRecord deleted;
        err = write_device_record(handle, dev_idx, deleted);
        if (err != ESP_OK) {
            nvs_close(handle);
            ESP_LOGE(kTag, "Failed to persist deletion of device %u: %s",
                     dev_idx, esp_err_to_name(err));
            return err;
        }

        remove_legacy_device_keys(handle, dev_idx);
        nvs_close(handle);
        return ESP_OK;
    }, [&]() -> esp_err_t {
        for (uint16_t slot = 0; slot < TUYA_DPS_PER_DEVICE; ++slot) {
            uint16_t endpoint_id = device.matter_ep[slot];
            if (endpoint_id == 0) {
                saved_matter_ep[dev_idx][slot] = 0;
                continue;
            }
            endpoint_t *endpoint = endpoint::get(matter_node, endpoint_id);
            if (endpoint) {
                esp_err_t err = endpoint::destroy(matter_node, endpoint);
                if (err != ESP_OK) {
                    ESP_LOGE(kTag, "Failed to remove endpoint %u for device %u: %s",
                             endpoint_id, dev_idx, esp_err_to_name(err));
                    return err;
                }
            }
            set_endpoint_route(dev_idx, slot, 0, 0);
            device.matter_ep[slot] = 0;
            saved_matter_ep[dev_idx][slot] = 0;
        }

        disconnect_device(dev_idx, nullptr);
        portENTER_CRITICAL(&reconnect_lock);
        attempted_devices[dev_idx] = false;
        reconnect_policy.reset_deadline(dev_idx);
        portEXIT_CRITICAL(&reconnect_lock);

        if (device.dev_id[0]) --configured_devices;
        delete device.codec;
        memset(&device, 0, sizeof(device));
        endpoints_need_rebuild[dev_idx] = false;
        device.socket_fd = -1;
        device.version = tuya_protocol_version::V33;
        return ESP_OK;
    }, [&]() {
        return restore_device_record(dev_idx, previous);
    }, [&](DeviceChangeRecovery state) {
        quarantine_device_change(dev_idx, state);
    });
}

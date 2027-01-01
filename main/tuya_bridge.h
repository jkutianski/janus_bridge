#pragma once

#include <stdint.h>
#include <esp_err.h>

#include <esp_matter.h>
#include "device_change.h"
#include "device_storage.h"
#include "tuya_protocol.h"

constexpr uint16_t TUYA_DEVICE_COUNT = 30;

enum class tuya_power_state : uint8_t {
    unknown,
    off,
    on,
};

enum class tuya_reconnect_mode : uint8_t {
    baseline,
    jitter_limited,
};

struct tuya_device_t {
    char name[32];
    char ip[16];
    char dev_id[32];
    char local_key[32];
    char type[16];
    uint16_t dp_count;
    tuya_protocol_version version;
    int socket_fd;
    uint16_t matter_ep[TUYA_DPS_PER_DEVICE];
    uint16_t dp_id[TUYA_DPS_PER_DEVICE];
    uint8_t mapping_count;
    bridge::DeviceMapping mappings[TUYA_DPS_PER_DEVICE];
    tuya::Codec *codec;
    uint8_t rx_buffer[4096];
    size_t rx_length;
    uint32_t sequence;
    bool session_started;
    bool session_ready;
    char last_error[32];
    char relay_status[16];
    char light_mode[16];
};

struct tuya_device_snapshot {
    char name[32];
    char ip[16];
    char dev_id[32];
    char local_key[32];
    char type[16];
    uint16_t dp_count;
    tuya_protocol_version version;
    uint16_t matter_ep[TUYA_DPS_PER_DEVICE];
    uint16_t dp_id[TUYA_DPS_PER_DEVICE];
    uint8_t mapping_count;
    bridge::DeviceMapping mappings[TUYA_DPS_PER_DEVICE];
    bool session_ready;
    char last_error[32];
    char relay_status[16];
    char light_mode[16];
};

struct ep_map_t {
    uint16_t dev_idx;
    uint8_t dp_slot;
    uint16_t dp_id;
};

esp_err_t tuya_bridge_init(esp_matter::node_t *node, esp_matter::endpoint_t *aggregator,
                           bool require_restored_endpoints);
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
    const bridge::DeviceMapping *mappings,
    uint8_t mapping_count,
    DeviceChangeRecovery &recovery);
esp_err_t tuya_bridge_send_dp(
    uint16_t dev_idx,
    uint16_t dp_id,
    const esp_matter_attr_val_t &value);
ep_map_t tuya_bridge_lookup_endpoint(uint16_t endpoint_id);
esp_err_t tuya_bridge_send_attribute(uint16_t endpoint_id, uint32_t cluster_id,
                                     uint32_t attribute_id, const esp_matter_attr_val_t &value);
uint16_t tuya_bridge_power_dp(uint16_t dev_idx);
esp_err_t tuya_bridge_send_power(uint16_t dev_idx, bool on);
esp_err_t tuya_bridge_send_setting(uint16_t dev_idx, bridge::MappingRole role,
                                   const char *device_id, const char *value);

uint16_t tuya_bridge_device_count(void);
esp_err_t tuya_bridge_get_device(uint16_t dev_idx, tuya_device_snapshot &snapshot);
tuya_power_state tuya_bridge_get_power_state(uint16_t dev_idx);
bool tuya_bridge_is_reachable(uint16_t dev_idx);
tuya_reconnect_mode tuya_bridge_get_reconnect_mode();
bool tuya_bridge_set_reconnect_mode(tuya_reconnect_mode mode);
esp_err_t tuya_bridge_delete_device(uint16_t dev_idx, DeviceChangeRecovery &recovery);

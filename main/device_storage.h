#pragma once

#include <cstdint>
#include <cstddef>
#include <type_traits>
#include <nvs.h>
#include "device_mappings.h"

constexpr uint16_t TUYA_DPS_PER_DEVICE = 4;

inline bool device_dp_ids_changed(uint16_t old_count, const uint16_t *old_ids,
                                  uint16_t new_count, const uint16_t *new_ids)
{
    if (old_count != new_count || !old_ids || !new_ids) return old_ids != new_ids;
    for (uint16_t slot = 0; slot < new_count; ++slot) {
        if (old_ids[slot] != new_ids[slot]) return true;
    }
    return false;
}

enum class tuya_protocol_version : uint8_t {
    V33 = 33,
    V34 = 34,
    V35 = 35,
};

struct DeviceConfig {
    char name[32]{};
    char ip[16]{};
    char dev_id[32]{};
    char local_key[32]{};
    char type[16]{};
    uint16_t dp_count = 0;
    tuya_protocol_version version = tuya_protocol_version::V33;
    uint8_t reserved = 0;
    uint16_t dp_id[TUYA_DPS_PER_DEVICE]{};
    uint8_t mapping_count = 0;
    bridge::DeviceMapping mappings[TUYA_DPS_PER_DEVICE]{};
};

// On-flash format; change the format version when changing this layout.
struct DeviceRecord {
    uint32_t format = 2;
    uint8_t active = 0;
    uint8_t reserved = 0;
    DeviceConfig config{};
    uint16_t endpoints[TUYA_DPS_PER_DEVICE]{};
    uint16_t reserved_end = 0;
};

static_assert(sizeof(bridge::DeviceMapping) == 68);
static_assert(sizeof(DeviceConfig) == 416 && offsetof(DeviceConfig, mappings) == 144);
static_assert(sizeof(DeviceRecord) == 436 && offsetof(DeviceRecord, config) == 8 &&
              offsetof(DeviceRecord, endpoints) == 424);
static_assert(std::is_trivially_copyable<DeviceRecord>::value);

bool valid_device_record(const DeviceRecord &record);
bool valid_device_ipv4(const char *ip);
esp_err_t read_device_record(nvs_handle_t handle, uint16_t dev_idx, DeviceRecord &record);
esp_err_t write_device_record(nvs_handle_t handle, uint16_t dev_idx, const DeviceRecord &record);
esp_err_t reset_old_device_records_once(nvs_handle_t handle, uint16_t capacity,
                                        bool *reset_performed = nullptr);

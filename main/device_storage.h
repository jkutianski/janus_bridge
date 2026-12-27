#pragma once

#include <cstdint>
#include <cstddef>
#include <type_traits>
#include <nvs.h>

constexpr uint16_t TUYA_DPS_PER_DEVICE = 4;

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
    char profile[16]{};
    uint16_t dp_count = 0;
    tuya_protocol_version version = tuya_protocol_version::V33;
    uint8_t reserved = 0;
    uint16_t dp_id[TUYA_DPS_PER_DEVICE]{};
};

// On-flash format; change the format version when changing this layout.
struct DeviceRecord {
    uint32_t format = 1;
    uint32_t profile_fingerprint = 0;
    uint8_t active = 0;
    uint8_t reserved = 0;
    DeviceConfig config{};
    uint16_t endpoints[TUYA_DPS_PER_DEVICE]{};
    uint16_t reserved_end = 0;
};

static_assert(sizeof(DeviceConfig) == 156 && offsetof(DeviceConfig, dp_id) == 148);
static_assert(sizeof(DeviceRecord) == 176 && offsetof(DeviceRecord, config) == 10 &&
              offsetof(DeviceRecord, endpoints) == 166);
static_assert(std::is_trivially_copyable<DeviceRecord>::value);

bool valid_device_record(const DeviceRecord &record);
bool valid_device_ipv4(const char *ip);
esp_err_t read_device_record(nvs_handle_t handle, uint16_t dev_idx, DeviceRecord &record);
esp_err_t write_device_record(nvs_handle_t handle, uint16_t dev_idx, const DeviceRecord &record);

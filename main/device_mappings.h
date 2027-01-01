#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>

struct cJSON;

namespace bridge {

enum class MappingRole : uint8_t { none, onoff, level, relay_status, light_mode };

struct DeviceMapping {
    uint16_t dp;
    MappingRole role;
    uint8_t endpoint;
    int32_t min;
    int32_t max;
    int32_t step;
    int8_t scale;
    uint8_t invert;
    char values[3][16];
};

inline bool valid_device_mappings(const DeviceMapping *mappings, uint8_t count)
{
    if (!mappings || count == 0 || count > 4) return false;
    unsigned onoff_count = 0;
    unsigned level_count = 0;
    bool relay_seen = false;
    bool light_seen = false;
    for (uint8_t slot = 0; slot < count; ++slot) {
        const auto &mapping = mappings[slot];
        if (!mapping.dp || mapping.invert > 1) return false;
        for (uint8_t previous = 0; previous < slot; ++previous) {
            if (mappings[previous].dp == mapping.dp) return false;
        }
        switch (mapping.role) {
        case MappingRole::onoff:
            if (mapping.endpoint != slot) return false;
            ++onoff_count;
            break;
        case MappingRole::level:
            if (mapping.endpoint >= count || mapping.scale < -6 || mapping.scale > 6 ||
                mapping.min < -1000000 ||
                mapping.max > 1000000 || mapping.min >= mapping.max ||
                mapping.step <= 0 || mapping.step > mapping.max - mapping.min ||
                mappings[mapping.endpoint].role != MappingRole::onoff) return false;
            ++level_count;
            break;
        case MappingRole::relay_status:
        case MappingRole::light_mode: {
            if (mapping.endpoint != UINT8_MAX) return false;
            bool &seen = mapping.role == MappingRole::relay_status ? relay_seen : light_seen;
            if (seen) return false;
            seen = true;
            for (unsigned i = 0; i < 3; ++i) {
                if (!std::memchr(mapping.values[i], '\0', sizeof(mapping.values[i])) ||
                    !mapping.values[i][0]) return false;
                for (unsigned previous = 0; previous < i; ++previous) {
                    if (std::strcmp(mapping.values[i], mapping.values[previous]) == 0) return false;
                }
            }
            break;
        }
        default:
            return false;
        }
    }
    return onoff_count > 0 && level_count <= 1 && (!level_count || onoff_count == 1);
}

inline int32_t mapping_to_matter(const DeviceMapping &mapping, int32_t raw)
{
    const int64_t width = static_cast<int64_t>(mapping.max) - mapping.min;
    const int64_t offset = static_cast<int64_t>(std::clamp(raw, mapping.min, mapping.max)) - mapping.min;
    return static_cast<int32_t>((offset * 254 + width / 2) / width);
}

inline int32_t mapping_to_tuya(const DeviceMapping &mapping, int32_t value)
{
    const int64_t width = static_cast<int64_t>(mapping.max) - mapping.min;
    const int64_t raw = mapping.min + (width * std::clamp<int32_t>(value, 0, 254) + 127) / 254;
    const int64_t steps = std::min<int64_t>((mapping.max - mapping.min) / mapping.step,
                                            (raw - mapping.min + mapping.step / 2) / mapping.step);
    return static_cast<int32_t>(mapping.min + steps * mapping.step);
}

bool parse_device_mappings(const cJSON *json, DeviceMapping *mappings, uint8_t &count);
cJSON *device_mappings_json(const DeviceMapping *mappings, uint8_t count);

} // namespace bridge

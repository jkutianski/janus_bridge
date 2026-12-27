#pragma once

#include "dp_profiles.h"
#include <algorithm>
#include <cstdint>

namespace bridge::profiles {

inline uint32_t fingerprint(const Profile &profile)
{
    uint32_t hash = 2166136261u;
    const auto add = [&hash](uint32_t value) {
        for (int i = 0; i < 4; ++i) {
            hash = (hash ^ (value & 0xffu)) * 16777619u;
            value >>= 8;
        }
    };
    for (const char *p = profile.type; *p; ++p) add(static_cast<uint8_t>(*p));
    add(profile.count);
    for (uint8_t i = 0; i < profile.count; ++i) {
        const Mapping &mapping = profile.mappings[i];
        add(static_cast<uint32_t>(mapping.role));
        add(mapping.dp);
        add(mapping.report);
        add(mapping.command);
        add(static_cast<uint32_t>(mapping.min));
        add(static_cast<uint32_t>(mapping.max));
        add(mapping.invert);
    }
    return hash;
}

inline int32_t to_matter(const Mapping &mapping, int32_t raw)
{
    const int32_t matter_max = mapping.role == Role::level ? 254 : 100;
    const int64_t width = static_cast<int64_t>(mapping.max) - mapping.min;
    const int64_t offset = static_cast<int64_t>(std::clamp(raw, mapping.min, mapping.max)) - mapping.min;
    int32_t value = static_cast<int32_t>((offset * matter_max + width / 2) / width);
    return mapping.invert ? matter_max - value : value;
}

inline int32_t to_tuya(const Mapping &mapping, int32_t value)
{
    const int32_t matter_max = mapping.role == Role::level ? 254 : 100;
    value = std::clamp<int32_t>(value, 0, matter_max);
    if (mapping.invert) value = matter_max - value;
    const int64_t width = static_cast<int64_t>(mapping.max) - mapping.min;
    return static_cast<int32_t>(mapping.min + (width * value + matter_max / 2) / matter_max);
}

} // namespace bridge::profiles

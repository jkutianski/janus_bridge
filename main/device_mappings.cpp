#include "device_mappings.h"

#include <cmath>
#include <cstdio>

#include <cJSON.h>

namespace bridge {
namespace {

bool integer(const cJSON *item, int32_t min, int32_t max, int32_t &value)
{
    if (!cJSON_IsNumber(item) || !std::isfinite(item->valuedouble) ||
        item->valuedouble < min || item->valuedouble > max ||
        std::trunc(item->valuedouble) != item->valuedouble) return false;
    value = static_cast<int32_t>(item->valuedouble);
    return true;
}

bool enum_value(const cJSON *values, const char *key, char (&output)[16])
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(values, key);
    if (!cJSON_IsString(item) || !item->valuestring) return false;
    const size_t size = std::strlen(item->valuestring);
    if (!size || size >= sizeof(output)) return false;
    std::memcpy(output, item->valuestring, size + 1);
    return true;
}

const char *role_name(MappingRole role)
{
    switch (role) {
    case MappingRole::onoff: return "onoff";
    case MappingRole::level: return "level";
    case MappingRole::relay_status: return "relay_status";
    case MappingRole::light_mode: return "light_mode";
    default: return nullptr;
    }
}

const char *const *value_names(MappingRole role)
{
    static const char *const relay[] = {"off", "on", "previous"};
    static const char *const light[] = {"follows_relay", "inverse_relay", "always_off"};
    return role == MappingRole::relay_status ? relay : light;
}

} // namespace

bool parse_device_mappings(const cJSON *json, DeviceMapping *mappings, uint8_t &count)
{
    count = 0;
    if (!cJSON_IsArray(json) || !mappings) return false;
    const int size = cJSON_GetArraySize(json);
    if (size < 1 || size > 4) return false;
    DeviceMapping parsed[4]{};
    int onoff = -1;
    unsigned onoff_count = 0;
    for (int i = 0; i < size; ++i) {
        const cJSON *item = cJSON_GetArrayItem(json, i);
        const cJSON *role = cJSON_GetObjectItemCaseSensitive(item, "role");
        const cJSON *values = cJSON_GetObjectItemCaseSensitive(item, "values");
        int32_t dp = 0;
        if (!cJSON_IsObject(item) || !cJSON_IsString(role) || !cJSON_IsObject(values) ||
            !integer(cJSON_GetObjectItemCaseSensitive(item, "dp"), 1, 65535, dp)) return false;
        auto &mapping = parsed[i];
        mapping.dp = static_cast<uint16_t>(dp);
        if (std::strcmp(role->valuestring, "onoff") == 0) {
            const cJSON *on = cJSON_GetObjectItemCaseSensitive(values, "on");
            const cJSON *off = cJSON_GetObjectItemCaseSensitive(values, "off");
            if (!cJSON_IsBool(on) || !cJSON_IsBool(off) ||
                cJSON_IsTrue(on) == cJSON_IsTrue(off)) return false;
            mapping.role = MappingRole::onoff;
            mapping.endpoint = static_cast<uint8_t>(i);
            mapping.invert = cJSON_IsFalse(on);
            onoff = i;
            ++onoff_count;
        } else if (std::strcmp(role->valuestring, "level") == 0) {
            int32_t scale = 0;
            if (!integer(cJSON_GetObjectItemCaseSensitive(values, "min"), -1000000, 1000000, mapping.min) ||
                !integer(cJSON_GetObjectItemCaseSensitive(values, "max"), -1000000, 1000000, mapping.max) ||
                !integer(cJSON_GetObjectItemCaseSensitive(values, "step"), 1, 2000000, mapping.step) ||
                !integer(cJSON_GetObjectItemCaseSensitive(values, "scale"), -6, 6, scale)) return false;
            mapping.role = MappingRole::level;
            mapping.scale = static_cast<int8_t>(scale);
        } else {
            mapping.role = std::strcmp(role->valuestring, "relay_status") == 0 ? MappingRole::relay_status :
                           std::strcmp(role->valuestring, "light_mode") == 0 ? MappingRole::light_mode :
                           MappingRole::none;
            if (mapping.role == MappingRole::none) return false;
            mapping.endpoint = UINT8_MAX;
            const auto names = value_names(mapping.role);
            for (unsigned j = 0; j < 3; ++j) {
                if (!enum_value(values, names[j], mapping.values[j])) return false;
            }
        }
    }
    for (int i = 0; i < size; ++i) {
        if (parsed[i].role == MappingRole::level) {
            if (onoff_count != 1) return false;
            parsed[i].endpoint = static_cast<uint8_t>(onoff);
        }
    }
    if (!valid_device_mappings(parsed, static_cast<uint8_t>(size))) return false;
    std::memcpy(mappings, parsed, static_cast<size_t>(size) * sizeof(*mappings));
    count = static_cast<uint8_t>(size);
    return true;
}

cJSON *device_mappings_json(const DeviceMapping *mappings, uint8_t count)
{
    if (!valid_device_mappings(mappings, count)) return nullptr;
    cJSON *array = cJSON_CreateArray();
    if (!array) return nullptr;
    for (uint8_t i = 0; i < count; ++i) {
        const auto &mapping = mappings[i];
        cJSON *item = cJSON_CreateObject();
        cJSON *values = item ? cJSON_AddObjectToObject(item, "values") : nullptr;
        bool ok = item && values && cJSON_AddNumberToObject(item, "dp", mapping.dp) &&
                  cJSON_AddStringToObject(item, "role", role_name(mapping.role));
        if (ok && mapping.role == MappingRole::onoff) {
            ok = cJSON_AddBoolToObject(values, "on", !mapping.invert) &&
                 cJSON_AddBoolToObject(values, "off", mapping.invert);
        } else if (ok && mapping.role == MappingRole::level) {
            ok = cJSON_AddNumberToObject(values, "min", mapping.min) &&
                 cJSON_AddNumberToObject(values, "max", mapping.max) &&
                 cJSON_AddNumberToObject(values, "step", mapping.step) &&
                 cJSON_AddNumberToObject(values, "scale", mapping.scale);
        } else if (ok) {
            const auto names = value_names(mapping.role);
            for (unsigned j = 0; ok && j < 3; ++j) {
                ok = cJSON_AddStringToObject(values, names[j], mapping.values[j]);
            }
        }
        if (!ok || !cJSON_AddItemToArray(array, item)) {
            cJSON_Delete(item);
            cJSON_Delete(array);
            return nullptr;
        }
    }
    return array;
}

} // namespace bridge

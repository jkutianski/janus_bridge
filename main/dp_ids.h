#pragma once

#include <cstdint>
#include <cJSON.h>

inline bool parse_device_dp_ids(const cJSON *count_item, const cJSON *ids_item,
                                uint16_t *ids, uint16_t capacity, uint16_t &count)
{
    if (!ids || capacity == 0) return false;
    if (count_item && (!cJSON_IsNumber(count_item) ||
                       count_item->valuedouble != count_item->valueint ||
                       count_item->valueint < 1 || count_item->valueint > capacity)) return false;
    count = count_item ? static_cast<uint16_t>(count_item->valueint) : capacity;
    uint16_t size = 0;
    if (ids_item) {
        if (!cJSON_IsArray(ids_item)) return false;
        const cJSON *item = nullptr;
        cJSON_ArrayForEach(item, ids_item) {
            if (size >= count || !cJSON_IsNumber(item) ||
                item->valuedouble != item->valueint ||
                item->valueint < 1 || item->valueint > 65535) return false;
            for (uint16_t i = 0; i < size; ++i) {
                if (ids[i] == item->valueint) return false;
            }
            ids[size++] = static_cast<uint16_t>(item->valueint);
        }
    }
    while (size < count) {
        uint16_t candidate = size + 1;
        bool used;
        do {
            used = false;
            for (uint16_t i = 0; i < size; ++i) {
                if (ids[i] == candidate) { used = true; break; }
            }
            if (used) ++candidate;
        } while (used);
        ids[size++] = candidate;
    }
    return true;
}

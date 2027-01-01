#include "device_storage.h"

#include <cstdio>
#include <cstring>

bool valid_device_ipv4(const char *ip)
{
    if (!ip) return false;
    bool all_zero = true;
    bool all_broadcast = true;
    for (int octet = 0; octet < 4; ++octet) {
        if (*ip < '0' || *ip > '9') return false;
        const char *start = ip;
        unsigned value = 0;
        while (*ip >= '0' && *ip <= '9') {
            value = value * 10 + static_cast<unsigned>(*ip++ - '0');
            if (value > 255) return false;
        }
        if (ip - start > 1 && *start == '0') return false;
        all_zero = all_zero && value == 0;
        all_broadcast = all_broadcast && value == 255;
        if (octet < 3) {
            if (*ip++ != '.') return false;
        } else if (*ip != '\0') {
            return false;
        }
    }
    return !all_zero && !all_broadcast;
}

bool valid_device_record(const DeviceRecord &record)
{
    if (record.format != 2 || record.active > 1 || record.reserved ||
        record.reserved_end || record.config.reserved) return false;
    if (!record.active) return true;
    const DeviceConfig &config = record.config;
    if (!memchr(config.name, '\0', sizeof(config.name)) ||
        !memchr(config.ip, '\0', sizeof(config.ip)) ||
        !memchr(config.dev_id, '\0', sizeof(config.dev_id)) ||
        !memchr(config.local_key, '\0', sizeof(config.local_key)) ||
        !memchr(config.type, '\0', sizeof(config.type)) ||
        !config.ip[0] || !config.dev_id[0] || strlen(config.local_key) != 16 ||
        config.dp_count == 0 || config.dp_count > TUYA_DPS_PER_DEVICE ||
        (config.version != tuya_protocol_version::V33 &&
         config.version != tuya_protocol_version::V34 &&
         config.version != tuya_protocol_version::V35)) return false;
    if (config.mapping_count) {
        if (config.mapping_count != config.dp_count ||
            !bridge::valid_device_mappings(config.mappings, config.mapping_count)) return false;
        bool level = false;
        for (uint16_t slot = 0; slot < config.dp_count; ++slot) {
            if (config.dp_id[slot] != config.mappings[slot].dp) return false;
            if (config.mappings[slot].role == bridge::MappingRole::level) level = true;
        }
        if ((level && std::strcmp(config.type, "dimmable") != 0) ||
            (!level && std::strcmp(config.type, "onoff") != 0 &&
             std::strcmp(config.type, "outlet") != 0)) return false;
    }
    for (uint16_t slot = 0; slot < config.dp_count; ++slot) {
        if (!config.dp_id[slot]) return false;
        for (uint16_t previous = 0; previous < slot; ++previous) {
            if (config.dp_id[slot] == config.dp_id[previous]) return false;
        }
    }
    return true;
}

esp_err_t read_device_record(nvs_handle_t handle, uint16_t dev_idx, DeviceRecord &record)
{
    char key[16];
    snprintf(key, sizeof(key), "dev%u.cfg", dev_idx);
    size_t size = sizeof(record);
    esp_err_t err = nvs_get_blob(handle, key, &record, &size);
    if (err != ESP_OK) return err;
    return size == sizeof(record) && valid_device_record(record) ? ESP_OK : ESP_ERR_INVALID_STATE;
}

esp_err_t write_device_record(nvs_handle_t handle, uint16_t dev_idx, const DeviceRecord &record)
{
    if (!valid_device_record(record)) return ESP_ERR_INVALID_ARG;
    char key[16];
    snprintf(key, sizeof(key), "dev%u.cfg", dev_idx);
    esp_err_t err = nvs_set_blob(handle, key, &record, sizeof(record));
    if (err == ESP_OK) err = nvs_commit(handle);
    return err;
}

esp_err_t reset_old_device_records_once(nvs_handle_t handle, uint16_t capacity,
                                        bool *reset_performed)
{
    constexpr char marker[] = "map_reset_v2";
    if (reset_performed) *reset_performed = false;
    uint8_t completed = 0;
    esp_err_t err = nvs_get_u8(handle, marker, &completed);
    if (err == ESP_OK) return completed == 1 ? ESP_OK : ESP_ERR_INVALID_STATE;
    if (err != ESP_ERR_NVS_NOT_FOUND) return err;

    constexpr const char *fields[] = {
        "ip", "id", "key", "ver", "name", "type", "prof", "pver", "dps"
    };
    for (uint16_t device = 0; device < capacity; ++device) {
        char key[16];
        const auto erase = [&](const char *name) {
            const esp_err_t result = nvs_erase_key(handle, name);
            return result == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : result;
        };
        for (const char *field : fields) {
            snprintf(key, sizeof(key), "dev%u.%s", device, field);
            err = erase(key);
            if (err != ESP_OK) return err;
        }
        for (uint16_t slot = 0; slot < TUYA_DPS_PER_DEVICE; ++slot) {
            snprintf(key, sizeof(key), "dev%u.dp%u", device, slot);
            err = erase(key);
            if (err != ESP_OK) return err;
            snprintf(key, sizeof(key), "dev%u.ep%u", device, slot);
            err = erase(key);
            if (err != ESP_OK) return err;
        }
        snprintf(key, sizeof(key), "dev%u.cfg", device);
        err = erase(key);
        if (err != ESP_OK) return err;
        err = nvs_commit(handle);
        if (err != ESP_OK) return err;
    }

    err = nvs_set_u8(handle, marker, 1);
    if (err == ESP_OK) err = nvs_commit(handle);
    if (err == ESP_OK && reset_performed) *reset_performed = true;
    return err;
}

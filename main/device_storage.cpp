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
    if (record.format != 1 || record.active > 1 || record.reserved ||
        record.reserved_end || record.config.reserved) return false;
    if (!record.active) return true;
    const DeviceConfig &config = record.config;
    if (!memchr(config.name, '\0', sizeof(config.name)) ||
        !memchr(config.ip, '\0', sizeof(config.ip)) ||
        !memchr(config.dev_id, '\0', sizeof(config.dev_id)) ||
        !memchr(config.local_key, '\0', sizeof(config.local_key)) ||
        !memchr(config.type, '\0', sizeof(config.type)) ||
        !memchr(config.profile, '\0', sizeof(config.profile)) ||
        !config.ip[0] || !config.dev_id[0] || strlen(config.local_key) != 16 ||
        config.dp_count == 0 || config.dp_count > TUYA_DPS_PER_DEVICE ||
        (config.version != tuya_protocol_version::V33 &&
         config.version != tuya_protocol_version::V34 &&
         config.version != tuya_protocol_version::V35)) return false;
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

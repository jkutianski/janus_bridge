#include "device_storage.h"
#include "device_change.h"

#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {
std::map<std::string, std::vector<uint8_t>> values;
enum class Failure { none, before_write, after_write, commit };
Failure failure = Failure::none;
const char *erase_failure_key = nullptr;

void check(bool value)
{
    if (!value) std::abort();
}

DeviceRecord record(const char *id, uint16_t endpoint)
{
    DeviceRecord result;
    result.active = 1;
    std::strcpy(result.config.ip, "192.0.2.1");
    std::strcpy(result.config.dev_id, id);
    std::strcpy(result.config.local_key, "0123456789abcdef");
    result.config.dp_count = 2;
    result.config.dp_id[0] = 2;
    result.config.dp_id[1] = 3;
    result.endpoints[0] = endpoint;
    return result;
}
}

esp_err_t nvs_get_blob(nvs_handle_t, const char *key, void *value, size_t *length)
{
    auto it = values.find(key);
    if (it == values.end()) return ESP_ERR_NVS_NOT_FOUND;
    if (*length < it->second.size()) return ESP_ERR_INVALID_SIZE;
    *length = it->second.size();
    std::memcpy(value, it->second.data(), *length);
    return ESP_OK;
}

esp_err_t nvs_set_blob(nvs_handle_t, const char *key, const void *value, size_t length)
{
    if (failure == Failure::before_write) return ESP_FAIL;
    const auto *bytes = static_cast<const uint8_t *>(value);
    values[key] = std::vector<uint8_t>(bytes, bytes + length);
    return failure == Failure::after_write ? ESP_FAIL : ESP_OK;
}

esp_err_t nvs_get_u8(nvs_handle_t, const char *key, uint8_t *value)
{
    const auto it = values.find(key);
    if (it == values.end()) return ESP_ERR_NVS_NOT_FOUND;
    if (it->second.size() != 1) return ESP_ERR_INVALID_SIZE;
    *value = it->second[0];
    return ESP_OK;
}

esp_err_t nvs_set_u8(nvs_handle_t handle, const char *key, uint8_t value)
{
    return nvs_set_blob(handle, key, &value, sizeof(value));
}

esp_err_t nvs_erase_key(nvs_handle_t, const char *key)
{
    if (erase_failure_key && std::strcmp(key, erase_failure_key) == 0) return ESP_FAIL;
    return values.erase(key) ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
}

esp_err_t nvs_commit(nvs_handle_t)
{
    return failure == Failure::commit ? ESP_FAIL : ESP_OK;
}

int main()
{
    const uint16_t old_ids[] = {1, 2};
    const uint16_t same_ids[] = {1, 2};
    const uint16_t changed_ids[] = {1, 3};
    check(!device_dp_ids_changed(2, old_ids, 2, same_ids));
    check(device_dp_ids_changed(2, old_ids, 2, changed_ids));
    check(device_dp_ids_changed(2, old_ids, 1, same_ids));
    const auto prior = record("prior", 17);
    check(write_device_record(1, 0, prior) == ESP_OK);
    check(write_device_record(1, 1, prior) == ESP_OK);
    values["dev0.ip"] = {1};
    values["dev1.ep3"] = {1};
    values["unrelated"] = {42};
    values["map_reset_v1"] = {1};
    erase_failure_key = "dev1.ep3";
    check(reset_old_device_records_once(1, 2) == ESP_FAIL);
    check(values.count("map_reset_v2") == 0 && values.count("unrelated") == 1 &&
          values.count("dev0.cfg") == 0 && values.count("dev1.cfg") == 1);
    erase_failure_key = nullptr;
    bool reset_performed = false;
    check(reset_old_device_records_once(1, 2, &reset_performed) == ESP_OK && reset_performed);
    check(values.count("dev0.cfg") == 0 && values.count("dev1.cfg") == 0 &&
          values.count("dev0.ip") == 0 && values.count("dev1.ep3") == 0 &&
          values.count("unrelated") == 1 && values.count("map_reset_v2") == 1);
    check(write_device_record(1, 0, prior) == ESP_OK);
    check(reset_old_device_records_once(1, 2, &reset_performed) == ESP_OK && !reset_performed);
    DeviceRecord after_reset;
    check(read_device_record(1, 0, after_reset) == ESP_OK && after_reset.active);

    values.clear();
    check(write_device_record(1, 0, prior) == ESP_OK);
    failure = Failure::commit;
    check(reset_old_device_records_once(1, 2) == ESP_FAIL);
    check(values.count("map_reset_v2") == 0);
    failure = Failure::none;
    check(reset_old_device_records_once(1, 2) == ESP_OK);
    check(values.count("dev0.cfg") == 0);

    values.clear();
    check(write_device_record(1, 0, prior) == ESP_OK);
    failure = Failure::before_write;
    check(reset_old_device_records_once(1, 2) == ESP_FAIL);
    check(values.count("dev0.cfg") == 0 && values.count("map_reset_v2") == 0);
    failure = Failure::none;
    check(reset_old_device_records_once(1, 2) == ESP_OK);

    values.clear();
    check(write_device_record(1, 0, prior) == ESP_OK);
    failure = Failure::after_write;
    check(reset_old_device_records_once(1, 2) == ESP_FAIL);
    check(values.count("dev0.cfg") == 0 && values.count("map_reset_v2") == 1);
    failure = Failure::none;
    check(reset_old_device_records_once(1, 2) == ESP_OK);
    values["map_reset_v2"] = {2};
    check(reset_old_device_records_once(1, 2) == ESP_ERR_INVALID_STATE);
    values["map_reset_v2"] = {1, 2};
    check(reset_old_device_records_once(1, 2) == ESP_ERR_INVALID_SIZE);
    values.clear();

    for (const char *ip : {"192.0.2.1", "1.1.1.1", "255.255.255.254", "0.0.0.1"}) {
        check(valid_device_ipv4(ip));
    }
    check(!valid_device_ipv4(nullptr));
    for (const char *ip : {"", "999.999.999.999", "192.168.100.123garbage",
                           "1.2.3", "1.2.3.4.5", "01.2.3.4", "1.2.3.-1",
                           "0.0.0.0", "255.255.255.255"}) {
        check(!valid_device_ipv4(ip));
    }
    DeviceRecord loaded;
    check(read_device_record(1, 4, loaded) == ESP_ERR_NVS_NOT_FOUND);
    DeviceRecord mapped = record("mapped", 31);
    std::strcpy(mapped.config.type, "dimmable");
    mapped.config.mapping_count = 2;
    mapped.config.mappings[0] = {2, bridge::MappingRole::onoff, 0, 0, 0, 0, 0, 0, {}};
    mapped.config.mappings[1] = {3, bridge::MappingRole::level, 0, 25, 255, 1, 0, 0, {}};
    check(write_device_record(1, 3, mapped) == ESP_OK);
    check(read_device_record(1, 3, loaded) == ESP_OK &&
          loaded.config.mapping_count == 2 && loaded.config.mappings[1].min == 25 &&
          loaded.config.mappings[1].max == 255);
    mapped.config.mappings[1].endpoint = 3;
    check(write_device_record(1, 3, mapped) == ESP_ERR_INVALID_ARG);
    mapped.format = 1;
    check(!valid_device_record(mapped));
    const auto old = record("old", 17);
    const auto updated = record("new", 29);
    check(write_device_record(1, 4, old) == ESP_OK);

    failure = Failure::before_write;
    check(write_device_record(1, 4, updated) == ESP_FAIL);
    check(read_device_record(1, 4, loaded) == ESP_OK);
    check(std::strcmp(loaded.config.dev_id, "old") == 0 && loaded.endpoints[0] == 17);

    failure = Failure::after_write;
    check(write_device_record(1, 4, updated) == ESP_FAIL);
    check(read_device_record(1, 4, loaded) == ESP_OK);
    check(std::strcmp(loaded.config.dev_id, "new") == 0 && loaded.endpoints[0] == 29);

    failure = Failure::commit;
    check(write_device_record(1, 4, old) == ESP_FAIL);
    check(read_device_record(1, 4, loaded) == ESP_OK);
    check(std::strcmp(loaded.config.dev_id, "old") == 0 && loaded.endpoints[0] == 17);

    failure = Failure::none;
    DeviceRecord invalid = old;
    invalid.config.dp_id[1] = invalid.config.dp_id[0];
    check(write_device_record(1, 4, invalid) == ESP_ERR_INVALID_ARG);
    invalid = old;
    std::memset(invalid.config.dev_id, 'x', sizeof(invalid.config.dev_id));
    check(write_device_record(1, 4, invalid) == ESP_ERR_INVALID_ARG);
    invalid = old;
    invalid.reserved = 1;
    check(write_device_record(1, 4, invalid) == ESP_ERR_INVALID_ARG);
    values["dev4.cfg"].resize(sizeof(DeviceRecord) - 1);
    check(read_device_record(1, 4, loaded) == ESP_ERR_INVALID_STATE);

    const DeviceRecord deleted;
    check(write_device_record(1, 4, deleted) == ESP_OK);
    check(read_device_record(1, 4, loaded) == ESP_OK && !loaded.active);

    for (const DeviceRecord &pending : {updated, deleted}) {
        failure = Failure::none;
        check(write_device_record(1, 4, old) == ESP_OK);
        DeviceChangeRecovery recovery = DeviceChangeRecovery::none;
        bool quarantined = false;
        const esp_err_t result = apply_device_change(
            recovery,
            [&]() { return write_device_record(1, 4, pending); },
            [&]() {
                if (pending.active) {
                    DeviceRecord partial = pending;
                    partial.endpoints[0] = 45;
                    check(write_device_record(1, 4, partial) == ESP_OK);
                }
                return ESP_FAIL;
            },
            [&]() { return write_device_record(1, 4, old); },
            [&](DeviceChangeRecovery state) {
                quarantined = true;
                check(state == DeviceChangeRecovery::restored);
            });
        check(result == ESP_FAIL && quarantined && recovery == DeviceChangeRecovery::restored);
        check(read_device_record(1, 4, loaded) == ESP_OK);
        check(loaded.active && std::strcmp(loaded.config.dev_id, "old") == 0 &&
              loaded.endpoints[0] == 17);
    }

    failure = Failure::none;
    check(write_device_record(1, 4, deleted) == ESP_OK);
    DeviceChangeRecovery creation_recovery = DeviceChangeRecovery::none;
    check(apply_device_change(
              creation_recovery,
              [&]() { return write_device_record(1, 4, updated); },
              []() { return ESP_FAIL; },
              [&]() { return write_device_record(1, 4, deleted); },
              [](DeviceChangeRecovery state) { check(state == DeviceChangeRecovery::restored); }) == ESP_FAIL);
    check(creation_recovery == DeviceChangeRecovery::restored);
    check(read_device_record(1, 4, loaded) == ESP_OK && !loaded.active);

    failure = Failure::none;
    check(write_device_record(1, 4, old) == ESP_OK);
    DeviceChangeRecovery recovery = DeviceChangeRecovery::none;
    bool quarantined = false;
    check(apply_device_change(
              recovery,
              [&]() { return write_device_record(1, 4, updated); },
              []() { return ESP_OK; },
              [&]() { std::abort(); return ESP_FAIL; },
              [&](DeviceChangeRecovery) { quarantined = true; }) == ESP_OK);
    check(!quarantined && recovery == DeviceChangeRecovery::none);
    check(read_device_record(1, 4, loaded) == ESP_OK &&
          std::strcmp(loaded.config.dev_id, "new") == 0);

    failure = Failure::none;
    check(write_device_record(1, 4, old) == ESP_OK);
    quarantined = false;
    check(apply_device_change(
              recovery,
              [&]() { return write_device_record(1, 4, updated); },
              [&]() { failure = Failure::before_write; return ESP_FAIL; },
              [&]() { return write_device_record(1, 4, old); },
              [&](DeviceChangeRecovery state) {
                  quarantined = true;
                  check(state == DeviceChangeRecovery::uncertain);
              }) == ESP_FAIL);
    check(quarantined && recovery == DeviceChangeRecovery::uncertain);
    check(read_device_record(1, 4, loaded) == ESP_OK &&
          std::strcmp(loaded.config.dev_id, "new") == 0);

    failure = Failure::after_write;
    quarantined = false;
    bool applied = false;
    check(apply_device_change(
              recovery,
              [&]() { return write_device_record(1, 4, old); },
              [&]() { applied = true; return ESP_OK; },
              [&]() { std::abort(); return ESP_FAIL; },
              [&](DeviceChangeRecovery state) {
                  quarantined = true;
                  check(state == DeviceChangeRecovery::uncertain);
              }) == ESP_FAIL);
    check(!applied && quarantined && recovery == DeviceChangeRecovery::uncertain);
    failure = Failure::none;
}

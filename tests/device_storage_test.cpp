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
    result.profile_fingerprint = 123;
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

esp_err_t nvs_commit(nvs_handle_t)
{
    return failure == Failure::commit ? ESP_FAIL : ESP_OK;
}

int main()
{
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

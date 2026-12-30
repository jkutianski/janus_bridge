#include "storage_startup.h"

#include <nvs.h>
#include <nvs_flash.h>

#include <cstdlib>
#include <cstring>
#include <initializer_list>

namespace {
constexpr esp_err_t no_free_pages = 0x110d;
constexpr esp_err_t newer_version = 0x1110;
esp_err_t main_result;
esp_err_t factory_result;
esp_err_t open_result;
esp_err_t write_result;
esp_err_t commit_result;
int main_inits;
int factory_inits;
int opens;
int writes;
int commits;
int closes;
int erases;

void check(bool value)
{
    if (!value) std::abort();
}

void reset()
{
    main_result = factory_result = open_result = write_result = commit_result = ESP_OK;
    main_inits = factory_inits = opens = writes = commits = closes = erases = 0;
}
}

esp_err_t nvs_flash_init() { ++main_inits; return main_result; }
esp_err_t nvs_flash_init_partition(const char *partition)
{
    check(std::strcmp(partition, "fctry") == 0);
    ++factory_inits;
    return factory_result;
}
esp_err_t nvs_flash_erase() { ++erases; return ESP_OK; }
esp_err_t nvs_flash_erase_partition(const char *) { ++erases; return ESP_OK; }
esp_err_t nvs_open_from_partition(const char *partition, const char *name,
                                  nvs_open_mode_t mode, nvs_handle_t *handle)
{
    check(std::strcmp(partition, "fctry") == 0);
    check(std::strcmp(name, "chip-factory") == 0 && mode == NVS_READWRITE);
    ++opens;
    if (open_result == ESP_OK) *handle = 1;
    return open_result;
}
esp_err_t nvs_set_str(nvs_handle_t, const char *, const char *)
{
    ++writes;
    return write_result;
}
esp_err_t nvs_set_u32(nvs_handle_t, const char *, uint32_t)
{
    ++writes;
    return write_result;
}
esp_err_t nvs_commit(nvs_handle_t) { ++commits; return commit_result; }
void nvs_close(nvs_handle_t) { ++closes; }

int main()
{
    for (esp_err_t error : {no_free_pages, newer_version, ESP_FAIL}) {
        reset();
        main_result = error;
        check(bridge::storage::initialize() == error);
        check(main_inits == 1 && factory_inits == 0 && opens == 0 && erases == 0);

        reset();
        factory_result = error;
        check(bridge::storage::initialize() == error);
        check(main_inits == 1 && factory_inits == 1 && opens == 0 && erases == 0);
    }

    reset();
    open_result = ESP_FAIL;
    check(bridge::storage::initialize() == ESP_FAIL);
    check(opens == 1 && writes == 0 && closes == 0 && erases == 0);

    reset();
    write_result = ESP_FAIL;
    check(bridge::storage::initialize() == ESP_FAIL);
    check(writes == 1 && commits == 0 && closes == 1 && erases == 0);

    reset();
    commit_result = ESP_FAIL;
    check(bridge::storage::initialize() == ESP_FAIL);
    check(writes == 5 && commits == 1 && closes == 1 && erases == 0);

    reset();
    check(bridge::storage::initialize() == ESP_OK);
    check(main_inits == 1 && factory_inits == 1 && opens == 1 &&
          writes == 5 && commits == 1 && closes == 1 && erases == 0);
}

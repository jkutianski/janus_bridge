#include "status_led.h"
#include <nvs.h>
#include <cassert>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {
std::map<std::string, std::vector<uint8_t>> stored;
std::map<std::string, std::vector<uint8_t>> pending;
esp_err_t commit_error = ESP_OK;
}
const char *esp_err_to_name(esp_err_t) { return "test error"; }
esp_err_t nvs_open(const char *name, nvs_open_mode_t, nvs_handle_t *handle)
{
    assert(std::strcmp(name, "status_led") == 0);
    *handle = 1;
    return ESP_OK;
}
esp_err_t nvs_get_blob(nvs_handle_t, const char *key, void *data, size_t *size)
{
    const auto it = stored.find(key);
    if (it == stored.end()) return ESP_ERR_NVS_NOT_FOUND;
    if (data && *size < it->second.size()) return ESP_ERR_INVALID_SIZE;
    if (data) std::memcpy(data, it->second.data(), it->second.size());
    *size = it->second.size();
    return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t, const char *key, const void *data, size_t size)
{
    const auto *bytes = static_cast<const uint8_t *>(data);
    pending[key] = std::vector<uint8_t>(bytes, bytes + size);
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t)
{
    if (commit_error != ESP_OK) return commit_error;
    for (const auto &item : pending) stored[item.first] = item.second;
    pending.clear();
    return ESP_OK;
}
void nvs_close(nvs_handle_t) {}

int main()
{
    using namespace bridge::led;
    const Timing ws2812 = timing(Model::ws2812);
    const Timing sk6812 = timing(Model::sk6812);
    assert(ws2812.zero_high == 4 && ws2812.zero_low == 8 &&
           ws2812.one_high == 8 && ws2812.one_low == 4);
    assert(sk6812.zero_high == 3 && sk6812.zero_low == 9 &&
           sk6812.one_high == 7 && sk6812.one_low == 6);
    uint8_t pixels[7]{};
    for (const auto &test : {std::pair<ColorOrder, std::vector<uint8_t>>{
                                 ColorOrder::rgb, {0x12, 0x34, 0x56}},
                             {ColorOrder::grb, {0x34, 0x12, 0x56}},
                             {ColorOrder::brg, {0x56, 0x12, 0x34}}}) {
        std::memset(pixels, 0xff, sizeof(pixels));
        encode_pixels(pixels, 2, 0x123456, test.first);
        assert(std::memcmp(pixels, test.second.data(), 3) == 0);
        assert(std::memcmp(pixels + 3, test.second.data(), 3) == 0);
        assert(pixels[6] == 0xff);
        encode_pixels(pixels, 1, 0, test.first);
        assert(pixels[0] == 0 && pixels[1] == 0 && pixels[2] == 0);
        assert(std::memcmp(pixels + 3, test.second.data(), 3) == 0);
    }
    std::vector<uint8_t> maximum_pixels(1024 * 3);
    encode_pixels(maximum_pixels.data(), 1024, 0x123456, ColorOrder::grb);
    for (std::size_t i = 0; i < 1024; ++i) {
        assert(maximum_pixels[i * 3] == 0x34 && maximum_pixels[i * 3 + 1] == 0x12 &&
               maximum_pixels[i * 3 + 2] == 0x56);
    }
    assert(select_state(true, true, true, true, true, false, true) == State::ota);
    assert(select_state(true, true, true, true, false, false, true) == State::boot);
    assert(select_state(false, true, true, true, false, false, true) == State::commissioning);
    assert(select_state(false, true, true, false, false, false, true) == State::window);
    assert(select_state(false, true, false, false, false, false, true) == State::uncommissioned);
    assert(select_state(false, false, false, false, false, false, false) == State::count);
    assert(select_state(false, false, false, false, false, true, false) == State::idle);
    assert(select_state(false, false, false, false, false, true, true) == State::web);
    assert(effect_level(Effect::blink, 0) == 100 && effect_level(Effect::blink, 500) == 0);
    assert(effect_level(Effect::breathe, 0) == 0 && effect_level(Effect::breathe, 1000) == 100);
    assert(activity_effect_level(Effect::solid, 29) == 100);
    assert(activity_effect_level(Effect::solid, 30) == 0);
    assert(activity_effect_level(Effect::blink, 14) == 100);
    assert(activity_effect_level(Effect::blink, 15) == 0);
    assert(activity_effect_level(Effect::breathe, 15) == 100);
    Settings activity_settings{};
    activity_settings.states[static_cast<unsigned>(State::tuya)] = {0xffffff, 30, Effect::solid};
    activity_settings.states[static_cast<unsigned>(State::matter)] = {0xffffff, 30, Effect::solid};
    Activity activity;
    activity.add(3);
    assert(activity.select(1000000, activity_settings) == State::tuya);
    activity.add(1);
    assert(activity.select(1029999, activity_settings) == State::tuya);
    assert(activity.select(1030000, activity_settings) == State::matter);
    assert(activity.select(1060000, activity_settings) == State::tuya);
    assert(activity.select(1090000, activity_settings) == State::count);
    activity_settings.states[static_cast<unsigned>(State::matter)].effect = Effect::off;
    activity.add(2);
    assert(activity.select(1100000, activity_settings) == State::count);
    activity.add(1);
    assert(activity.select(1100000, activity_settings) == State::tuya);
    activity.clear();
    assert(activity.select(1100001, activity_settings) == State::count);
    Settings settings{};
    assert(get_settings(settings) == ESP_ERR_INVALID_STATE);
    assert(initialize_settings() == ESP_OK && stored["profiles_v3"].size() == 46);
    const uint32_t initialized_revision = get_settings_revision();
    assert(initialized_revision != 0);
    assert(get_settings(settings) == ESP_OK);
    const Setting expected_defaults[] = {
#ifdef STATUS_LED_TEST_CUSTOM_DEFAULTS
        {0x123abc, 37, Effect::solid}, {0xfaff0c, 50, Effect::breathe},
        {0x387bff, 50, Effect::blink}, {0x387bff, 50, Effect::breathe},
        {0xfb1910, 50, Effect::off}, {0xffffff, 48, Effect::solid},
        {0x135724, 7, Effect::solid}, {0x00ff00, 2, Effect::off},
        {0xabcdef, 13, Effect::breathe},
#else
        {0x387bff, 50, Effect::breathe}, {0xfaff0c, 50, Effect::breathe},
        {0x387bff, 50, Effect::blink}, {0x387bff, 50, Effect::breathe},
        {0xfb1910, 50, Effect::breathe}, {0xffffff, 50, Effect::off},
        {0x387bff, 2, Effect::solid}, {0x00ff00, 2, Effect::solid},
        {0xff0000, 50, Effect::blink},
#endif
    };
    for (unsigned i = 0; i < state_count; ++i) {
        assert(settings.states[i].color == expected_defaults[i].color &&
               settings.states[i].brightness == expected_defaults[i].brightness &&
               settings.states[i].effect == expected_defaults[i].effect);
    }
    settings.states[static_cast<unsigned>(State::tuya)].effect = Effect::off;
    settings.states[static_cast<unsigned>(State::matter)].effect = Effect::off;
    settings.states[static_cast<unsigned>(State::web)] = {0x112233, 42, Effect::breathe};
    settings.states[2] = {0x123456, 77, Effect::blink};
    assert(set_settings(settings) == ESP_OK);
    assert(get_settings_revision() != initialized_revision);
    settings.states[2] = {};
    assert(initialize_settings() == ESP_OK && get_settings(settings) == ESP_OK);
    assert(settings.states[2].color == 0x123456 && settings.states[2].brightness == 77 &&
           settings.states[2].effect == Effect::blink);
    assert(settings.states[static_cast<unsigned>(State::tuya)].effect == Effect::off);
    assert(settings.states[static_cast<unsigned>(State::matter)].effect == Effect::off);
    assert(settings.states[static_cast<unsigned>(State::web)].color == 0x112233 &&
           settings.states[static_cast<unsigned>(State::web)].brightness == 42 &&
           settings.states[static_cast<unsigned>(State::web)].effect == Effect::breathe);
    stored["profiles_v2"] = std::vector<uint8_t>(stored["profiles_v3"].begin(),
                                                 stored["profiles_v3"].begin() + 41);
    stored["profiles_v2"][0] = 2;
    stored.erase("profiles_v3");
    stored["profiles_v2"][0] = 4;
    assert(initialize_settings() == ESP_ERR_INVALID_SIZE);
    stored["profiles_v2"][0] = 2;
    const auto old_profiles = stored["profiles_v2"];
    assert(initialize_settings() == ESP_OK && get_settings(settings) == ESP_OK);
    assert(settings.states[2].color == 0x123456 && settings.states[2].brightness == 77);
    assert(settings.states[static_cast<unsigned>(State::web)].color == expected_defaults[8].color &&
           settings.states[static_cast<unsigned>(State::web)].brightness == expected_defaults[8].brightness &&
           settings.states[static_cast<unsigned>(State::web)].effect == expected_defaults[8].effect);
    assert(set_settings(settings) == ESP_OK);
    assert(stored["profiles_v2"] == old_profiles);
    stored["profiles"] = std::vector<uint8_t>(stored["profiles_v3"].begin(),
                                               stored["profiles_v3"].begin() + 26);
    stored["profiles"][0] = 1;
    stored.erase("profiles_v2");
    stored.erase("profiles_v3");
    assert(initialize_settings() == ESP_OK && get_settings(settings) == ESP_OK);
    assert(settings.states[2].color == 0x123456 && settings.states[2].brightness == 77);
    assert(settings.states[static_cast<unsigned>(State::idle)].effect == Effect::off);
    assert(settings.states[static_cast<unsigned>(State::tuya)].effect == Effect::off);
    assert(settings.states[static_cast<unsigned>(State::matter)].effect == Effect::off);
    settings.states[static_cast<unsigned>(State::tuya)] = {0x112233, 42, Effect::solid};
    assert(set_settings(settings) == ESP_OK);
    assert(initialize_settings() == ESP_OK && get_settings(settings) == ESP_OK);
    assert(settings.states[static_cast<unsigned>(State::tuya)].color == 0x112233 &&
           settings.states[static_cast<unsigned>(State::tuya)].brightness == 42 &&
           settings.states[static_cast<unsigned>(State::tuya)].effect == Effect::solid);
    for (State state : {State::tuya, State::matter}) {
        const unsigned index = static_cast<unsigned>(state);
        const Effect saved = settings.states[index].effect;
        for (Effect effect : {Effect::blink, Effect::breathe}) {
            settings.states[index].effect = effect;
            assert(set_settings(settings) == ESP_ERR_INVALID_ARG);
        }
        settings.states[index].effect = saved;
    }
    stored["profiles_v3"][1 + static_cast<unsigned>(State::tuya) * 5 + 4] =
        static_cast<uint8_t>(Effect::blink);
    stored["profiles_v3"][1 + static_cast<unsigned>(State::matter) * 5 + 4] =
        static_cast<uint8_t>(Effect::breathe);
    assert(initialize_settings() == ESP_OK && get_settings(settings) == ESP_OK);
    assert(settings.states[static_cast<unsigned>(State::tuya)].effect == Effect::blink);
    assert(settings.states[static_cast<unsigned>(State::matter)].effect == Effect::breathe);
    assert(set_settings(settings) == ESP_ERR_INVALID_ARG);
    settings.states[static_cast<unsigned>(State::tuya)].effect = Effect::solid;
    settings.states[static_cast<unsigned>(State::matter)].effect = Effect::off;
    assert(set_settings(settings) == ESP_OK);
    settings.states[2].brightness = 101;
    assert(set_settings(settings) == ESP_ERR_INVALID_ARG);
    settings.states[2].brightness = 1;
    commit_error = ESP_FAIL;
    assert(set_settings(settings) == ESP_FAIL);
    assert(get_settings(settings) == ESP_OK && settings.states[2].brightness == 77);
    commit_error = ESP_OK;
    stored["profiles_v3"][0] = 4;
    assert(initialize_settings() == ESP_ERR_INVALID_SIZE);
    assert(get_settings(settings) == ESP_ERR_INVALID_STATE);
    stored.erase("profiles_v3");
    stored["profiles"][0] = 2;
    assert(initialize_settings() == ESP_ERR_INVALID_SIZE);
}

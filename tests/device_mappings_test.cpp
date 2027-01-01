#include "device_mappings.h"

#include <cstdlib>
#include <cstring>

#include <cJSON.h>

namespace {
void check(bool value) { if (!value) std::abort(); }
}

int main()
{
    const char *text = R"([
      {"dp":1,"role":"onoff","values":{"on":true,"off":false}},
      {"dp":3,"role":"level","values":{"min":25,"max":255,"step":1,"scale":0}},
      {"dp":14,"role":"relay_status","values":{"off":"off","on":"on","previous":"memory"}},
      {"dp":15,"role":"light_mode","values":{"follows_relay":"relay","inverse_relay":"pos","always_off":"none"}}
    ])";
    cJSON *json = cJSON_Parse(text);
    check(json != nullptr);
    bridge::DeviceMapping mappings[4]{};
    uint8_t count = 0;
    check(bridge::parse_device_mappings(json, mappings, count) && count == 4);
    check(mappings[1].endpoint == 0 && mappings[2].endpoint == UINT8_MAX);
    check(bridge::mapping_to_matter(mappings[1], 25) == 0);
    check(bridge::mapping_to_matter(mappings[1], 255) == 254);
    check(bridge::mapping_to_tuya(mappings[1], 0) == 25);
    check(bridge::mapping_to_tuya(mappings[1], 254) == 255);
    check(std::strcmp(mappings[2].values[2], "memory") == 0);
    cJSON *encoded = bridge::device_mappings_json(mappings, count);
    bridge::DeviceMapping restored[4]{};
    uint8_t restored_count = 0;
    check(encoded && bridge::parse_device_mappings(encoded, restored, restored_count));
    check(restored_count == count && restored[1].min == 25 && restored[1].max == 255 &&
          std::strcmp(restored[2].values[2], "memory") == 0);
    cJSON_Delete(encoded);
    cJSON_Delete(json);

    mappings[1].step = 6;
    mappings[1].min = 0;
    mappings[1].max = 10;
    check(bridge::mapping_to_tuya(mappings[1], 254) == 6);
    mappings[1].step = 0;
    check(!bridge::valid_device_mappings(mappings, count));
    mappings[1].step = 1;
    mappings[1].endpoint = 3;
    check(!bridge::valid_device_mappings(mappings, count));
    mappings[1].endpoint = 0;
    mappings[3].dp = mappings[2].dp;
    check(!bridge::valid_device_mappings(mappings, count));
}

#include "tuya_discovery_json.h"

#include <cassert>
#include <cstring>

int main()
{
    char payload[] = R"(prefix{"ip":"192.0.2.1","gwId":"device-id","version":"3.5"}suffix)";
    char original[sizeof(payload)];
    std::memcpy(original, payload, sizeof(payload));
    cJSON *device = bridge::parse_discovery_json(payload);
    assert(device);
    const cJSON *ip = cJSON_GetObjectItem(device, "ip");
    const cJSON *id = cJSON_GetObjectItem(device, "gwId");
    const cJSON *version = cJSON_GetObjectItem(device, "version");
    assert(cJSON_IsString(ip) && std::strcmp(ip->valuestring, "192.0.2.1") == 0);
    assert(cJSON_IsString(id) && std::strcmp(id->valuestring, "device-id") == 0);
    assert(cJSON_IsString(version) && std::strcmp(version->valuestring, "3.5") == 0);
    assert(std::memcmp(original, payload, sizeof(payload)) == 0);
    cJSON_Delete(device);

    device = bridge::parse_discovery_json("{}");
    assert(device && cJSON_IsObject(device));
    cJSON_Delete(device);
    assert(!bridge::parse_discovery_json("no object"));
    assert(!bridge::parse_discovery_json(R"({"ip":"192.0.2.1")"));
    assert(!bridge::parse_discovery_json(R"({"ip":})"));
}

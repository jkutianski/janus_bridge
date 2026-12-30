#pragma once

#include <cstring>
#include <cJSON.h>

namespace bridge {

inline cJSON *parse_discovery_json(const char *text)
{
    const char *start = std::strchr(text, '{');
    const char *end = start ? std::strrchr(start, '}') : nullptr;
    return end ? cJSON_ParseWithLength(start, static_cast<size_t>(end - start + 1))
               : nullptr;
}

}

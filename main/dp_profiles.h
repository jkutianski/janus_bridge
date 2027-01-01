#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace bridge::profiles {

enum class Role { onoff, level, position, contact, motion, relay_status, light_mode };
enum class SupportLevel { full, partial, experimental };

struct Mapping {
    Role role;
    uint16_t dp;
    bool report;
    bool command;
    int32_t min;
    int32_t max;
    bool invert;
};

struct Profile {
    char id[16];
    char name[48];
    char type[16];
    uint8_t count;
    Mapping mappings[4];
    SupportLevel support;
};

// On failure, profiles is empty and error describes the invalid input.
// Unscaled roles have min/max zero; explicit scales are limited to +/-1000000.
bool parse(const char *json, std::vector<Profile>& profiles, std::string& error);
const Profile *find(const std::vector<Profile>& profiles, const char *id);
const Mapping *find_role(const Profile& profile, Role role);
const Mapping *find_command_role(const Profile& profile, Role role);
const Mapping *find_dp(const Profile& profile, uint16_t dp);
const char *support_name(SupportLevel support);
bool valid_enum_value(Role role, const char *value);

} // namespace bridge::profiles

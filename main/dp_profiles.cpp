#include "dp_profiles.h"

#include <cmath>
#include <cstring>
#include <initializer_list>
#include <memory>

#include <cJSON.h>

namespace bridge::profiles {
namespace {

bool fail(std::string& error, const char *message)
{
    error = message;
    return false;
}

// cJSON accepts some non-JSON number spellings and raw string controls, and
// cannot represent embedded NULs. Validate syntax before decoding with cJSON.
class Syntax {
public:
    explicit Syntax(const char *text) : p_(text) {}
    bool valid()
    {
        if (!p_ || !value(0)) return false;
        space();
        return *p_ == '\0';
    }

private:
    const char *p_;
    static bool digit(char c) { return c >= '0' && c <= '9'; }
    void space()
    {
        while (*p_ == ' ' || *p_ == '\t' || *p_ == '\r' || *p_ == '\n') ++p_;
    }
    bool string()
    {
        if (*p_++ != '"') return false;
        while (*p_ && *p_ != '"') {
            if (static_cast<unsigned char>(*p_) < 0x20) return false;
            if (*p_++ != '\\') continue;
            if (*p_ == 'u') {
                ++p_;
                unsigned code = 0;
                for (int i = 0; i < 4; ++i) {
                    const char c = *p_;
                    unsigned n;
                    if (digit(c)) n = c - '0';
                    else if (c >= 'a' && c <= 'f') n = c - 'a' + 10;
                    else if (c >= 'A' && c <= 'F') n = c - 'A' + 10;
                    else return false;
                    code = code * 16 + n;
                    ++p_;
                }
                if (code == 0) return false;
            } else {
                if (!*p_ || !std::strchr("\"\\/bfnrt", *p_)) return false;
                ++p_;
            }
        }
        if (*p_ != '"') return false;
        ++p_;
        return true;
    }
    bool number()
    {
        const char *start = p_;
        if (*p_ == '-') ++p_;
        if (*p_ == '0') ++p_;
        else {
            if (*p_ < '1' || *p_ > '9') return false;
            while (digit(*p_)) ++p_;
        }
        if (*p_ == '.') {
            ++p_;
            if (!digit(*p_)) return false;
            while (digit(*p_)) ++p_;
        }
        const char *mantissa_end = p_;
        int64_t exponent = 0;
        if (*p_ == 'e' || *p_ == 'E') {
            ++p_;
            const bool negative = *p_ == '-';
            if (*p_ == '+' || *p_ == '-') ++p_;
            if (!digit(*p_)) return false;
            while (digit(*p_)) {
                if (exponent < 1000000000) exponent = exponent * 10 + (*p_ - '0');
                ++p_;
            }
            if (negative) exponent = -exponent;
        }
        // All numbers in this schema are integers. Check the decimal spelling
        // too: strtod can round a fractional value to an integer or underflow.
        int64_t fractional = 0;
        int64_t trailing_zeros = 0;
        bool after_point = false;
        bool nonzero = false;
        for (const char *p = start; p != mantissa_end; ++p) {
            if (*p == '.') after_point = true;
            else if (digit(*p)) {
                if (after_point) ++fractional;
                if (*p != '0') {
                    nonzero = true;
                    trailing_zeros = 0;
                } else ++trailing_zeros;
            }
        }
        return !nonzero || fractional - exponent <= trailing_zeros;
    }
    bool value(unsigned depth)
    {
        if (depth > 16) return false;
        space();
        if (*p_ == '"') return string();
        if (*p_ == '-' || digit(*p_)) return number();
        for (const char *literal : {"true", "false", "null"}) {
            const auto length = std::strlen(literal);
            if (std::strncmp(p_, literal, length) == 0) {
                p_ += length;
                return true;
            }
        }
        const bool object = *p_ == '{';
        if (!object && *p_ != '[') return false;
        const char end = object ? '}' : ']';
        ++p_;
        space();
        if (*p_ == end) { ++p_; return true; }
        for (;;) {
            if (object) {
                if (*p_ != '"' || !string()) return false;
                space();
                if (*p_ != ':') return false;
                ++p_;
            }
            if (!value(depth + 1)) return false;
            space();
            if (*p_ == end) { ++p_; return true; }
            if (*p_ != ',') return false;
            ++p_;
            space();
        }
    }
};

const cJSON *field(const cJSON *object, const char *key)
{
    return cJSON_GetObjectItemCaseSensitive(object, key);
}

bool fields(const cJSON *object, std::initializer_list<const char *> allowed,
            std::string& error)
{
    if (!cJSON_IsObject(object)) return fail(error, "Expected an object");
    for (const cJSON *item = object->child; item; item = item->next) {
        bool known = false;
        for (const char *key : allowed) {
            if (std::strcmp(item->string, key) == 0) known = true;
        }
        if (!known) return fail(error, "Unknown property");
        for (const cJSON *previous = object->child; previous != item; previous = previous->next) {
            if (std::strcmp(previous->string, item->string) == 0)
                return fail(error, "Duplicate property");
        }
    }
    return true;
}

bool text(const cJSON *item, char *destination, size_t capacity, bool identifier)
{
    if (!cJSON_IsString(item) || !item->valuestring) return false;
    const size_t length = std::strlen(item->valuestring);
    if (!length || length >= capacity) return false;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(item->valuestring); *p; ++p) {
        if (identifier) {
            if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') ||
                  *p == '_' || *p == '-')) return false;
        } else if (*p < 0x20 || *p == 0x7f) return false;
    }
    std::memcpy(destination, item->valuestring, length + 1);
    return true;
}

bool integer(const cJSON *item, int32_t low, int32_t high, int32_t& result)
{
    if (!cJSON_IsNumber(item)) return false;
    const double value = item->valuedouble;
    if (!std::isfinite(value) || value < low || value > high || std::trunc(value) != value)
        return false;
    result = static_cast<int32_t>(value);
    return true;
}

bool boolean(const cJSON *object, const char *key, bool& result)
{
    const cJSON *item = field(object, key);
    if (!item) return true;
    if (!cJSON_IsBool(item)) return false;
    result = cJSON_IsTrue(item);
    return true;
}

bool mapping(const cJSON *object, const char *type, Mapping& out, std::string& error)
{
    if (!fields(object, {"role", "dp", "report", "command", "direction", "dpType",
                         "min", "max", "invert"}, error))
        return false;
    const cJSON *role = field(object, "role");
    if (!cJSON_IsString(role)) return fail(error, "Invalid or missing role");
    if (std::strcmp(role->valuestring, "onoff") == 0) out.role = Role::onoff;
    else if (std::strcmp(role->valuestring, "level") == 0) out.role = Role::level;
    else if (std::strcmp(role->valuestring, "position") == 0) out.role = Role::position;
    else if (std::strcmp(role->valuestring, "contact") == 0) out.role = Role::contact;
    else if (std::strcmp(role->valuestring, "motion") == 0) out.role = Role::motion;
    else if (std::strcmp(role->valuestring, "relay_status") == 0) out.role = Role::relay_status;
    else if (std::strcmp(role->valuestring, "light_mode") == 0) out.role = Role::light_mode;
    else return fail(error, "Unknown role");

    const bool light = std::strcmp(type, "dimmable") == 0 || std::strcmp(type, "rgb") == 0;
    const bool compatible =
        (out.role == Role::onoff && (light || std::strcmp(type, "onoff") == 0 || std::strcmp(type, "outlet") == 0)) ||
        (out.role == Role::level && light) ||
        (out.role == Role::position && std::strcmp(type, "cover") == 0) ||
        (out.role == Role::motion && std::strcmp(type, "cover") == 0) ||
        (out.role == Role::contact && std::strcmp(type, "sensor") == 0) ||
        ((out.role == Role::relay_status || out.role == Role::light_mode) &&
         (light || std::strcmp(type, "onoff") == 0 || std::strcmp(type, "outlet") == 0));
    if (!compatible) return fail(error, "Role incompatible with profile type");
    int32_t dp = 0;
    if (!integer(field(object, "dp"), 1, 65535, dp)) return fail(error, "Invalid or missing DP");
    out.dp = static_cast<uint16_t>(dp);
    out.report = out.role != Role::motion;
    out.command = out.role != Role::contact;
    const cJSON *direction = field(object, "direction");
    if (direction) {
        if (!cJSON_IsString(direction)) return fail(error, "Invalid direction");
        if (std::strcmp(direction->valuestring, "report") == 0) {
            out.report = true;
            out.command = false;
        } else if (std::strcmp(direction->valuestring, "command") == 0) {
            out.report = false;
            out.command = true;
        } else if (std::strcmp(direction->valuestring, "both") != 0) {
            return fail(error, "Invalid direction");
        } else {
            out.report = true;
            out.command = true;
        }
    }
    const bool direction_report = out.report;
    const bool direction_command = out.command;
    if (!boolean(object, "report", out.report) || !boolean(object, "command", out.command) ||
        !boolean(object, "invert", out.invert)) return fail(error, "Directions and invert must be boolean");
    if (direction && (out.report != direction_report || out.command != direction_command))
        return fail(error, "Conflicting direction and report/command");
    if ((!out.report && !out.command) || (out.role == Role::contact && out.command) ||
        (out.role == Role::motion && (out.report || !out.command || out.invert)) ||
        ((out.role == Role::relay_status || out.role == Role::light_mode) && out.invert))
        return fail(error, "Invalid mapping directions");

    const bool scaled = out.role == Role::level || out.role == Role::position;
    const cJSON *dp_type = field(object, "dpType");
    const char *expected_type = scaled ? "value" :
        (out.role == Role::motion || out.role == Role::relay_status || out.role == Role::light_mode ? "enum" : "bool");
    if (dp_type && (!cJSON_IsString(dp_type) ||
                    std::strcmp(dp_type->valuestring, expected_type) != 0))
        return fail(error, "Unsupported or incompatible DP type");
    const cJSON *min = field(object, "min");
    const cJSON *max = field(object, "max");
    if (!scaled && (min || max)) return fail(error, "Scale not allowed for this role");
    out.min = 0;
    out.max = scaled ? (out.role == Role::level ? 254 : 100) : 0;
    if (min || max) {
        if (!integer(min, -1000000, 1000000, out.min) ||
            !integer(max, -1000000, 1000000, out.max) || out.min >= out.max)
            return fail(error, "Invalid scale: provide integer min < max within +/-1000000");
    }
    return true;
}

bool profile(const cJSON *object, Profile& out, std::string& error)
{
    if (!fields(object, {"id", "name", "type", "supportLevel", "mappings"}, error)) return false;
    if (!text(field(object, "id"), out.id, sizeof(out.id), true)) return fail(error, "Invalid or missing profile ID");
    if (!text(field(object, "name"), out.name, sizeof(out.name), false)) return fail(error, "Invalid or missing profile name");
    if (!text(field(object, "type"), out.type, sizeof(out.type), true)) return fail(error, "Invalid or missing profile type");
    bool known = false;
    for (const char *type : {"onoff", "outlet", "dimmable", "rgb", "cover", "sensor"}) {
        if (std::strcmp(out.type, type) == 0) known = true;
    }
    if (!known) return fail(error, "Unknown profile type");
    out.support = std::strcmp(out.type, "rgb") == 0 ? SupportLevel::partial : SupportLevel::full;
    const cJSON *support = field(object, "supportLevel");
    if (support) {
        if (!cJSON_IsString(support)) return fail(error, "Invalid support level");
        if (std::strcmp(support->valuestring, "full") == 0) out.support = SupportLevel::full;
        else if (std::strcmp(support->valuestring, "partial") == 0) out.support = SupportLevel::partial;
        else if (std::strcmp(support->valuestring, "experimental") == 0) out.support = SupportLevel::experimental;
        else return fail(error, "Invalid support level");
    }
    if (std::strcmp(out.type, "rgb") == 0 && out.support == SupportLevel::full)
        return fail(error, "RGB color translation is not implemented");
    const cJSON *mappings = field(object, "mappings");
    if (!cJSON_IsArray(mappings)) return fail(error, "Mappings must be an array");
    const int count = cJSON_GetArraySize(mappings);
    if (count < 1 || count > 4) return fail(error, "Mappings must contain 1..4 entries");
    for (const cJSON *item = mappings->child; item; item = item->next) {
        Mapping value{};
        if (!mapping(item, out.type, value, error)) return false;
        if (find_dp(out, value.dp)) return fail(error, "Duplicate mapping DP");
        for (uint8_t i = 0; i < out.count; ++i) {
            const Mapping& previous = out.mappings[i];
            if (previous.role == value.role &&
                ((previous.report && value.report) || (previous.command && value.command)))
                return fail(error, "Ambiguous mapping role and direction");
        }
        out.mappings[out.count++] = value;
    }
    return true;
}

} // namespace

bool parse(const char *json, std::vector<Profile>& profiles, std::string& error)
{
    profiles.clear();
    error.clear();
    if (!Syntax(json).valid()) return fail(error, "Invalid JSON syntax or embedded NUL");
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(cJSON_Parse(json), cJSON_Delete);
    if (!root) return fail(error, "Invalid JSON or allocation failure");
    const cJSON *items = root.get();
    if (cJSON_IsObject(items)) {
        if (!fields(items, {"schemaVersion", "profiles"}, error)) return false;
        int32_t version = 0;
        if (!integer(field(items, "schemaVersion"), 1, 1, version))
            return fail(error, "Unsupported schema version");
        items = field(items, "profiles");
    }
    if (!cJSON_IsArray(items) || !items->child) return fail(error, "Profiles must be a nonempty array");
    std::vector<Profile> parsed;
    for (const cJSON *item = items->child; item; item = item->next) {
        Profile value{};
        if (!profile(item, value, error)) return false;
        if (find(parsed, value.id)) return fail(error, "Duplicate profile ID");
        parsed.push_back(value);
    }
    profiles.swap(parsed);
    return true;
}

const Profile *find(const std::vector<Profile>& profiles, const char *id)
{
    if (!id) return nullptr;
    for (const auto& profile : profiles) {
        if (std::strcmp(profile.id, id) == 0) return &profile;
    }
    return nullptr;
}

const Mapping *find_role(const Profile& profile, Role role)
{
    for (unsigned i = 0; i < profile.count && i < 4; ++i) {
        if (profile.mappings[i].role == role) return &profile.mappings[i];
    }
    return nullptr;
}

const Mapping *find_command_role(const Profile& profile, Role role)
{
    for (unsigned i = 0; i < profile.count && i < 4; ++i) {
        if (profile.mappings[i].role == role && profile.mappings[i].command)
            return &profile.mappings[i];
    }
    return nullptr;
}

const char *support_name(SupportLevel support)
{
    switch (support) {
    case SupportLevel::full: return "full";
    case SupportLevel::partial: return "partial";
    case SupportLevel::experimental: return "experimental";
    }
    return "experimental";
}

bool valid_enum_value(Role role, const char *value)
{
    if (!value) return false;
    if (role == Role::relay_status)
        return std::strcmp(value, "off") == 0 || std::strcmp(value, "on") == 0 ||
               std::strcmp(value, "memory") == 0;
    if (role == Role::light_mode)
        return std::strcmp(value, "relay") == 0 || std::strcmp(value, "pos") == 0 ||
               std::strcmp(value, "none") == 0;
    return false;
}

const Mapping *find_dp(const Profile& profile, uint16_t dp)
{
    for (unsigned i = 0; i < profile.count && i < 4; ++i) {
        if (profile.mappings[i].dp == dp) return &profile.mappings[i];
    }
    return nullptr;
}

} // namespace bridge::profiles

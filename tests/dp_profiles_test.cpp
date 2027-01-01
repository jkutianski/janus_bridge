#include "dp_profiles.h"
#include "dp_mapping.h"
#include "dp_ids.h"

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>
#include <cJSON.h>

using namespace bridge::profiles;

static void check(bool condition)
{
    if (!condition) {
        std::cerr << "dp_profiles_test failed\n";
        std::abort();
    }
}

static std::string document(const std::string& mapping, const std::string& type = "dimmable")
{
    return "[{\"id\":\"synthetic\",\"name\":\"Synthetic device\",\"type\":\"" + type +
           "\",\"mappings\":[" + mapping + "]}]";
}

static void rejected(const char *json)
{
    std::vector<Profile> profiles(1);
    std::string error;
    if (parse(json, profiles, error)) {
        std::cerr << "Unexpected acceptance: " << (json ? json : "(null)") << '\n';
        std::abort();
    }
    check(profiles.empty());
    check(!error.empty());
}

static void rejected(const std::string& json) { rejected(json.c_str()); }

static void test_valid_and_defaults()
{
    const char *json = R"([
        {"id":"switch_1","name":"Synthetic switch","type":"onoff",
         "mappings":[{"role":"onoff","dp":1}]},
        {"id":"socket-1","name":"Synthetic outlet","type":"outlet",
         "mappings":[{"role":"onoff","dp":65535,"report":false,"command":true,"invert":true}]},
        {"id":"dimmer","name":"Synthetic dimmer","type":"dimmable",
         "mappings":[{"role":"onoff","dp":1},{"role":"level","dp":2}]},
        {"id":"rgb","name":"Synthetic RGB","type":"rgb",
         "mappings":[{"role":"level","dp":3,"min":-1000000,"max":1000000,"command":false}]},
        {"id":"blind","name":"Synthetic blind","type":"cover",
         "mappings":[{"role":"position","dp":4}]},
        {"id":"door","name":"Synthetic contact","type":"sensor",
         "mappings":[{"role":"contact","dp":5,"command":false}]}
    ])";
    std::vector<Profile> profiles(1);
    std::string error = "old error";
    check(parse(json, profiles, error));
    check(error.empty() && profiles.size() == 6);
    const Profile *dimmer = find(profiles, "dimmer");
    check(dimmer && dimmer->count == 2);
    const Mapping *level = find_role(*dimmer, Role::level);
    check(level && level == find_dp(*dimmer, 2));
    check(level->min == 0 && level->max == 254 && level->report && level->command && !level->invert);
    const Mapping *onoff = find_role(profiles[0], Role::onoff);
    check(onoff && onoff->min == 0 && onoff->max == 0 && onoff->report && onoff->command);
    const Mapping *socket = find_dp(profiles[1], 65535);
    check(socket && !socket->report && socket->command && socket->invert);
    check(profiles[3].mappings[0].min == -1000000 && profiles[3].mappings[0].max == 1000000);
    check(!profiles[3].mappings[0].command);
    check(profiles[4].mappings[0].min == 0 && profiles[4].mappings[0].max == 100);
    check(profiles[5].mappings[0].report && !profiles[5].mappings[0].command);
    check(profiles[5].mappings[0].min == 0 && profiles[5].mappings[0].max == 0);
    check(!find(profiles, "missing") && !find(profiles, nullptr));
    check(!find_role(*dimmer, Role::contact) && !find_dp(*dimmer, 99));

    check(parse(document(R"({"role":"contact","dp":1})", "sensor").c_str(), profiles, error));
    check(profiles.size() == 1 && !profiles[0].mappings[0].command && profiles[0].mappings[0].report);
    check(parse(document(R"({"role":"position","dp":1,"min":-50,"max":500,"invert":true})", "cover").c_str(), profiles, error));
    check(profiles[0].mappings[0].min == -50 && profiles[0].mappings[0].max == 500);
}

static void test_mapping_errors()
{
    for (const char *mapping : {
        R"({})", R"(null)", R"([])", R"(true)",
        R"({"role":"level"})", R"({"dp":1})",
        R"({"role":null,"dp":1})", R"({"role":1,"dp":1})",
        R"({"role":"Level","dp":1})", R"({"role":"color","dp":1})",
        R"({"role":"level","dp":0})", R"({"role":"level","dp":-1})",
        R"({"role":"level","dp":65536})", R"({"role":"level","dp":1.5})",
        R"({"role":"level","dp":1.000000000000000000001})",
        R"({"role":"level","dp":"1"})", R"({"role":"level","dp":true})",
        R"({"role":"level","dp":null})", R"({"role":"level","dp":[]})",
        R"({"role":"level","dp":1e1000})",
        R"({"role":"level","dp":1,"report":0})",
        R"({"role":"level","dp":1,"command":"true"})",
        R"({"role":"level","dp":1,"report":null})",
        R"({"role":"level","dp":1,"command":null})",
        R"({"role":"level","dp":1,"report":false,"command":false})",
        R"({"role":"level","dp":1,"invert":1})",
        R"({"role":"level","dp":1,"invert":null})",
        R"({"role":"level","dp":1,"min":0})",
        R"({"role":"level","dp":1,"max":100})",
        R"({"role":"level","dp":1,"min":1,"max":1})",
        R"({"role":"level","dp":1,"min":2,"max":1})",
        R"({"role":"level","dp":1,"min":0.5,"max":10})",
        R"({"role":"level","dp":1,"min":1e-999,"max":10})",
        R"({"role":"level","dp":1,"min":0,"max":10.5})",
        R"({"role":"level","dp":1,"min":"0","max":10})",
        R"({"role":"level","dp":1,"min":0,"max":true})",
        R"({"role":"level","dp":1,"min":null,"max":10})",
        R"({"role":"level","dp":1,"min":-1000001,"max":10})",
        R"({"role":"level","dp":1,"min":0,"max":1000001})",
        R"({"role":"level","dp":1,"min":-1e1000,"max":10})",
        R"({"role":"onoff","dp":1,"min":0,"max":1})",
        R"({"role":"onoff","dp":1,"max":null})",
        R"({"role":"level","dp":1,"extra":true})",
        R"({"role":"level","dp":1,"DP":2})",
        R"({"role":"level","role":"onoff","dp":1})",
        R"({"role":"level","dp":1,"dp":2})",
        R"({"role":"level","dp":1,"report":true,"report":true})",
        R"({"role":"level","dp":1,"command":true,"command":true})",
        R"({"role":"level","dp":1,"invert":false,"invert":false})",
        R"({"role":"level","dp":1,"min":0,"min":1,"max":2})",
        R"({"role":"level","dp":1,"min":0,"max":2,"max":3})",
        R"({"role":"level","dp":1,"d\u0070":2})",
        R"({"role":"level","dp":1},{"role":"level","dp":2})",
        R"({"role":"onoff","dp":1},{"role":"level","dp":1})"
    }) rejected(document(mapping));
    rejected(document(R"({"role":"contact","dp":1,"command":true})", "sensor"));
    rejected(document(R"({"role":"contact","dp":1,"report":false})", "sensor"));
    rejected(document(R"({"role":"contact","dp":1,"min":0,"max":1})", "sensor"));
    rejected(document(R"({"role":"position","dp":1,"min":0})", "cover"));
}

static void test_compatibility()
{
    const char *types[] = {"onoff", "outlet", "dimmable", "rgb", "cover", "sensor"};
    const char *roles[] = {"onoff", "level", "position", "contact"};
    for (unsigned t = 0; t < 6; ++t) {
        for (unsigned r = 0; r < 4; ++r) {
            const bool expected = (r == 0 && t < 4) || (r == 1 && (t == 2 || t == 3)) ||
                                  (r == 2 && t == 4) || (r == 3 && t == 5);
            const auto json = document(std::string("{\"role\":\"") + roles[r] + "\",\"dp\":1}", types[t]);
            std::vector<Profile> profiles;
            std::string error;
            check(parse(json.c_str(), profiles, error) == expected);
            check(expected ? error.empty() : (!error.empty() && profiles.empty()));
        }
    }
}

static void test_profile_errors()
{
    for (const char *json : {
        "", " ", "null", "{}", "[]", "[null]", "[1]", "[[]]", "[true]",
        R"([{"id":"x","name":"X","type":"onoff"}])",
        R"([{"id":"x","name":"X","type":"onoff","mappings":[]}])",
        R"([{"id":"x","name":"X","type":"onoff","mappings":{}}])",
        R"([{"id":"x","name":"X","type":"onoff","mappings":null}])",
        R"([{"name":"X","type":"onoff","mappings":[{"role":"onoff","dp":1}]}])",
        R"([{"id":"x","type":"onoff","mappings":[{"role":"onoff","dp":1}]}])",
        R"([{"id":"x","name":"X","mappings":[{"role":"onoff","dp":1}]}])"
    }) rejected(json);
    rejected(nullptr);

    const std::string base = document(R"({"role":"onoff","dp":1})", "onoff");
    for (const auto& replacement : std::vector<std::pair<std::string, std::string>>{
        {R"("id":"synthetic")", R"("id":"")"},
        {R"("id":"synthetic")", R"("id":"Upper")"},
        {R"("id":"synthetic")", R"("id":"a.b")"},
        {R"("id":"synthetic")", R"("id":"with space")"},
        {R"("id":"synthetic")", R"("id":"abcdefghijklmnop")"},
        {R"("id":"synthetic")", R"("id":"\u00e9")"},
        {R"("id":"synthetic")", R"("id":null)"},
        {R"("id":"synthetic")", R"("id":123)"},
        {R"("id":"synthetic")", R"("id":"x","id":"y")"},
        {R"("name":"Synthetic device")", R"("name":"")"},
        {R"("name":"Synthetic device")", R"("name":"line\nbreak")"},
        {R"("name":"Synthetic device")", R"("name":"\u007f")"},
        {R"("name":"Synthetic device")", R"("name":"x\u0000y")"},
        {R"("name":"Synthetic device")", R"("name":false)"},
        {R"("name":"Synthetic device")", R"("name":[] )"},
        {R"("name":"Synthetic device")", R"("name":"x","name":"y")"},
        {R"("type":"onoff")", R"("type":"unknown")"},
        {R"("type":"onoff")", R"("type":"ONOFF")"},
        {R"("type":"onoff")", R"("type":null)"},
        {R"("type":"onoff")", R"("type":1)"},
        {R"("type":"onoff")", R"("type":"onoff","type":"onoff")"},
        {R"("mappings":[)", R"("extra":1,"mappings":[)"},
        {R"("mappings":[)", R"("mappings":[],"mappings":[)"},
        {R"("id":"synthetic")", R"("id":"x","id\u0000":"y")"}
    }) {
        std::string json = base;
        json.replace(json.find(replacement.first), replacement.first.size(), replacement.second);
        rejected(json);
    }
    const std::string object = base.substr(1, base.size() - 2);
    rejected("[" + object + "," + object + "]");
    rejected("[" + object + ",{}]"); // A late error must discard the first profile.
    rejected(document(R"({"role":"onoff","dp":1},{"role":"onoff","dp":2},{"role":"onoff","dp":3},{"role":"onoff","dp":4},{"role":"onoff","dp":5})", "onoff"));
    std::string long_name = base;
    long_name.replace(long_name.find("Synthetic device"), std::strlen("Synthetic device"), std::string(48, 'a'));
    rejected(long_name);

    std::string boundaries = base;
    boundaries.replace(boundaries.find("synthetic"), 9, std::string(15, 'a'));
    boundaries.replace(boundaries.find("Synthetic device"), std::strlen("Synthetic device"), std::string(47, 'b'));
    std::vector<Profile> profiles;
    std::string error;
    check(parse(boundaries.c_str(), profiles, error));
    check(std::strlen(profiles[0].id) == 15 && std::strlen(profiles[0].name) == 47);
    check(parse(document(R"({"role":"onoff","dp":1})", "onoff").c_str(), profiles, error));
    check(parse(document(R"({"role":"level","dp":1.0,"min":-1e2,"max":2.54e2})").c_str(), profiles, error));
    check(profiles[0].mappings[0].min == -100 && profiles[0].mappings[0].max == 254);
}

static void test_syntax_errors()
{
    for (const char *mapping : {
        R"({"role":"level","dp":01})", R"({"role":"level","dp":+1})",
        R"({"role":"level","dp":1.})", R"({"role":"level","dp":.1})",
        R"({"role":"level","dp":1e})", R"({"role":"level","dp":1e+})",
        R"({"role":"level","dp":NaN})", R"({"role":"level","dp":Infinity})",
        R"({"role":"level","dp":1,})", R"({"role":"level","dp":1} ,)",
        R"({"role":"level\q","dp":1})", R"({"role":"\uD800","dp":1})",
        R"({"role":"\uDC00","dp":1})", R"({"role":"level\u0000","dp":1})"
    }) rejected(document(mapping));
    const auto valid = document(R"({"role":"level","dp":1})");
    rejected(valid + " garbage");
    rejected(valid + "[]");
    rejected(valid.substr(0, valid.size() - 1));
    rejected(document("{\"role\":\"level\n\",\"dp\":1}"));
    rejected(document("{\"role\":\"level\",\"dp\":\v1}"));
    rejected("[" + std::string(32, '[') + "0" + std::string(32, ']') + "]");
}

static void test_versioned_and_split_mappings()
{
    const char *json = R"({"schemaVersion":1,"profiles":[
        {"id":"split","name":"Split","type":"dimmable","supportLevel":"experimental",
         "mappings":[
           {"role":"onoff","dp":1,"direction":"report","dpType":"bool"},
           {"role":"onoff","dp":2,"direction":"command","dpType":"bool"},
           {"role":"level","dp":3,"direction":"both","dpType":"value"}
         ]}
    ]})";
    std::vector<Profile> profiles;
    std::string error;
    check(parse(json, profiles, error));
    check(profiles.size() == 1 && profiles[0].support == SupportLevel::experimental);
    check(find_dp(profiles[0], 1)->report && !find_dp(profiles[0], 1)->command);
    check(find_command_role(profiles[0], Role::onoff)->dp == 2);
    check(find_command_role(profiles[0], Role::level)->dp == 3);
    check(!find_command_role(profiles[0], Role::position));
    check(parse(document(R"({"role":"onoff","dp":1})", "rgb").c_str(), profiles, error));
    check(profiles[0].support == SupportLevel::partial);
    const uint32_t legacy = fingerprint(profiles[0]);
    check(parse(R"({"schemaVersion":1,"profiles":[{"id":"synthetic","name":"Renamed","type":"rgb","supportLevel":"experimental","mappings":[{"role":"onoff","dp":1,"direction":"both","dpType":"bool"}]}]})",
                profiles, error));
    check(fingerprint(profiles[0]) == legacy);

    for (const char *invalid : {
        R"({"schemaVersion":2,"profiles":[]})",
        R"({"schemaVersion":1,"profiles":[]})",
        R"({"schemaVersion":1,"schemaVersion":1,"profiles":[]})",
        R"({"schemaVersion":1,"profiles":[],"other":0})",
        R"({"profiles":[]})"
    }) rejected(invalid);
    for (const char *invalid : {
        R"({"role":"level","dp":1,"direction":"unknown"})",
        R"({"role":"level","dp":1,"direction":null})",
        R"({"role":"level","dp":1,"direction":"command","report":true})",
        R"({"role":"level","dp":1,"dpType":"bool"})",
        R"({"role":"level","dp":1,"dpType":"enum"})",
        R"({"role":"level","dp":1,"dpType":"string"})",
        R"({"role":"level","dp":1,"dpType":"raw"})",
        R"({"role":"level","dp":1,"dpType":null})",
        R"({"role":"level","dp":1,"direction":"report"},{"role":"level","dp":2,"direction":"report"})",
        R"({"role":"level","dp":1,"direction":"command"},{"role":"level","dp":2,"direction":"command"})",
        R"({"role":"level","dp":1,"direction":"report"},{"role":"level","dp":1,"direction":"command"})"
    }) rejected(document(invalid));
    rejected(document(R"({"role":"contact","dp":1,"direction":"both"})", "sensor"));
    rejected(R"({"schemaVersion":1,"profiles":[{"id":"rgb","name":"RGB","type":"rgb","supportLevel":"full","mappings":[{"role":"onoff","dp":1}]}]})");
}

static void test_device_dp_ids()
{
    for (const char *text : {
             R"({"count":2,"ids":[65536]})", R"({"count":2,"ids":[65537]})",
             R"({"count":2,"ids":[1,1]})", R"({"count":2,"ids":[1.5]})",
             R"({"count":2,"ids":[1,2,3]})", R"({"count":5,"ids":[1]})",
             R"({"count":2.5,"ids":[1]})", R"({"count":2,"ids":"1"})"}) {
        cJSON *root = cJSON_Parse(text);
        check(root != nullptr);
        uint16_t ids[4]{};
        uint16_t count = 0;
        check(!parse_device_dp_ids(cJSON_GetObjectItem(root, "count"),
                                   cJSON_GetObjectItem(root, "ids"), ids, 4, count));
        cJSON_Delete(root);
    }
    cJSON *root = cJSON_Parse(R"({"count":2,"ids":[2]})");
    check(root != nullptr);
    uint16_t ids[4]{};
    uint16_t count = 0;
    check(parse_device_dp_ids(cJSON_GetObjectItem(root, "count"),
                              cJSON_GetObjectItem(root, "ids"), ids, 4, count));
    check(count == 2 && ids[0] == 2 && ids[1] == 3);
    cJSON_Delete(root);
}

static void test_cover_motion_mapping()
{
    const auto json = document(
        R"({"role":"motion","dp":1,"direction":"command","dpType":"enum"},)"
        R"({"role":"position","dp":2,"direction":"command","invert":true},)"
        R"({"role":"position","dp":3,"direction":"report","invert":true})",
        "cover");
    std::vector<Profile> profiles;
    std::string error;
    check(parse(json.c_str(), profiles, error));
    const auto *motion = find_command_role(profiles[0], Role::motion);
    const auto *position = find_command_role(profiles[0], Role::position);
    const auto *reported = find_dp(profiles[0], 3);
    check(motion && motion->dp == 1 && !motion->report);
    check(position && position->dp == 2 && !position->report);
    check(reported && reported->report && !reported->command);
    check(to_tuya(*position, 0) == 100 && to_tuya(*position, 100) == 0);
    check(to_matter(*reported, 100) == 0 && to_matter(*reported, 0) == 100);
    rejected(document(R"({"role":"motion","dp":1,"direction":"both","dpType":"enum"})", "cover"));
    rejected(document(R"({"role":"motion","dp":1,"dpType":"value"})", "cover"));
    rejected(document(R"({"role":"motion","dp":1,"invert":true})", "cover"));
    rejected(document(R"({"role":"motion","dp":1})", "onoff"));
}

static void test_web_setting_mappings()
{
    std::vector<Profile> profiles;
    std::string error;
    const auto json = document(
        R"({"role":"onoff","dp":1},{"role":"relay_status","dp":14,"dpType":"enum"},)"
        R"({"role":"light_mode","dp":15,"dpType":"enum"})", "onoff");
    check(parse(json.c_str(), profiles, error));
    check(find_command_role(profiles[0], Role::relay_status)->dp == 14);
    check(find_dp(profiles[0], 15)->role == Role::light_mode);
    check(valid_enum_value(Role::relay_status, "off"));
    check(valid_enum_value(Role::relay_status, "on"));
    check(valid_enum_value(Role::relay_status, "memory"));
    check(!valid_enum_value(Role::relay_status, "power_off"));
    check(!valid_enum_value(Role::relay_status, "power_on"));
    check(!valid_enum_value(Role::relay_status, "last"));
    check(!valid_enum_value(Role::relay_status, "toggle"));
    check(valid_enum_value(Role::light_mode, "relay"));
    check(valid_enum_value(Role::light_mode, "pos"));
    check(valid_enum_value(Role::light_mode, "none"));
    check(!valid_enum_value(Role::light_mode, "power_off"));
    check(!valid_enum_value(Role::onoff, "relay"));
    rejected(document(R"({"role":"relay_status","dp":14,"dpType":"bool"})", "onoff"));
    rejected(document(R"({"role":"light_mode","dp":15,"invert":true})", "onoff"));
}

int main(int argc, char **argv)
{
    test_valid_and_defaults();
    test_mapping_errors();
    test_compatibility();
    test_profile_errors();
    test_syntax_errors();
    test_versioned_and_split_mappings();
    test_device_dp_ids();
    test_cover_motion_mapping();
    test_web_setting_mappings();
    if (argc == 2) {
        std::ifstream file(argv[1], std::ios::binary);
        check(static_cast<bool>(file));
        const std::string json{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
        std::vector<Profile> profiles;
        std::string error;
        if (!parse(json.c_str(), profiles, error)) {
            std::cerr << "Invalid compiled profiles: " << error << '\n';
            std::abort();
        }
        check(!profiles.empty());
        for (const auto &variant : {std::pair<const char *, bool>{"cover_123_open", true},
                                    {"cover_123_close", false}}) {
            const auto *cover = find(profiles, variant.first);
            check(cover != nullptr && cover->support == SupportLevel::experimental);
            const auto *motion = find_command_role(*cover, Role::motion);
            const auto *target = find_command_role(*cover, Role::position);
            const auto *current = find_dp(*cover, 3);
            check(motion && motion->dp == 1 && !motion->report);
            check(target && target->dp == 2 && !target->report);
            check(current && current->role == Role::position && current->report && !current->command);
            check(to_tuya(*target, 0) == (variant.second ? 100 : 0));
            check(to_tuya(*target, 100) == (variant.second ? 0 : 100));
            check(to_matter(*current, 0) == (variant.second ? 100 : 0));
            check(to_matter(*current, 100) == (variant.second ? 0 : 100));
        }
    }
    std::cout << "dp_profiles_test passed\n";
}

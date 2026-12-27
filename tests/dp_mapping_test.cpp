#include "dp_mapping.h"
#include <cassert>

int main()
{
    using namespace bridge::profiles;
    Mapping level{Role::level, 2, true, true, 10, 1000, false};
    assert(to_matter(level, -100) == 0);
    assert(to_matter(level, 1000) == 254);
    assert(to_tuya(level, 0) == 10);
    assert(to_tuya(level, 254) == 1000);
    assert(to_tuya(level, 999) == 1000);
    assert(to_matter(level, to_tuya(level, 127)) == 127);
    level.invert = true;
    assert(to_matter(level, 10) == 254);
    assert(to_matter(level, 1000) == 0);
    assert(to_tuya(level, 0) == 1000);
    assert(to_tuya(level, 254) == 10);

    Mapping position{Role::position, 3, true, true, -100, 100, false};
    assert(to_matter(position, 0) == 50);
    assert(to_tuya(position, 50) == 0);
    position.invert = true;
    assert(to_matter(position, -100) == 100);
    assert(to_tuya(position, 100) == -100);

    Profile profile{};
    profile.type[0] = 'x';
    profile.count = 1;
    profile.mappings[0] = level;
    const uint32_t original = fingerprint(profile);
    profile.name[0] = 'n';
    assert(fingerprint(profile) == original);
    profile.support = SupportLevel::experimental;
    assert(fingerprint(profile) == original);
    profile.mappings[0].dp = 9;
    assert(fingerprint(profile) != original);
}

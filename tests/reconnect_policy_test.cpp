#include <cassert>

#include "reconnect_policy.h"

int main()
{
    using Policy = ReconnectPolicy<3>;
    using Mode = Policy::Mode;
    Policy policy;
    assert(policy.mode() == Mode::baseline);
    assert(policy.begin(0, true, 1000000, 0));
    assert(policy.begin(1, false, 1000000, 0));
    assert(!policy.begin(0, false, 1000000, 0));
    assert(!policy.set_mode(Mode::jitter_limited));
    policy.finish(0, false, 1100000, 0);
    policy.finish(1, true, 1100000, 0);
    assert(policy.set_mode(Mode::jitter_limited));

    assert(!policy.begin(0, true, 2000000, 2000));
    assert(!policy.begin(0, true, 5999999, 0));
    assert(policy.begin(0, true, 6000000, 0));
    assert(!policy.begin(1, false, 6000000, 0));
    policy.finish(0, false, 6000000, 500);
    assert(!policy.begin(0, true, 8499999, 0));
    assert(policy.begin(0, true, 8500000, 0));
    policy.finish(0, true, 8500000, 0);
    assert(!policy.begin(0, true, 9000000, 0));
    assert(policy.begin(0, true, 11000000, 0));
    policy.finish(0, true, 11000000, 0);

    assert(policy.begin(2, false, 12000000, 0));
    policy.finish(2, false, 12000000, 2001);
    assert(!policy.begin(2, true, 13999999, 0));
    assert(policy.begin(2, true, 14000000, 0));
    policy.finish(2, true, 14000000, 0);
    assert(policy.set_mode(Mode::baseline));
    assert(policy.begin(1, true, 14000000, 0));
    policy.finish(1, true, 14000000, 0);
    return 0;
}

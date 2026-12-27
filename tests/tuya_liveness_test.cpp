#include <cassert>

#include "tuya_liveness.h"

int main()
{
    using Action = TuyaLiveness::Action;
    TuyaLiveness state;
    const int64_t start = 1000000;

    state.connected(start);
    assert(state.poll(start + TuyaLiveness::response_timeout_us - 1) == Action::none);
    assert(state.poll(start + TuyaLiveness::response_timeout_us) == Action::timeout);

    state.connected(start);
    state.response(start + 1);
    const int64_t probe_time = start + 1 + TuyaLiveness::probe_interval_us;
    assert(state.poll(probe_time - 1) == Action::none);
    assert(state.poll(probe_time) == Action::probe);
    state.probed(probe_time);
    assert(state.poll(probe_time + TuyaLiveness::response_timeout_us - 1) == Action::none);
    assert(state.poll(probe_time + TuyaLiveness::response_timeout_us) == Action::timeout);

    state.response(probe_time + 2);
    assert(state.poll(probe_time + TuyaLiveness::response_timeout_us) == Action::probe);
    state.connected(probe_time + 3);
    assert(state.poll(probe_time + 3 + TuyaLiveness::response_timeout_us - 1) == Action::none);
    return 0;
}

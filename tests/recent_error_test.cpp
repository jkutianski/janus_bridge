#include <cassert>
#include <cstring>
#include <string>

#include "recent_error.h"

static void test_expiry()
{
    bridge::RecentError state;
    const auto initial = state.current(0);
    assert(std::strcmp(initial.device_error.data(), "none") == 0);
    assert(initial.device_error_count == 0);
    assert(std::strcmp(initial.oled_error.data(), "Dev errors 15m: 0") == 0);

    state.record("dev0", 0, "Session key rejected", 0);
    const auto recent = state.current(bridge::RecentError::window_us - 1);
    assert(std::strcmp(recent.device_error.data(), "Device 0: Session key rejected") == 0);
    assert(recent.device_error_count == 1);
    assert(std::strcmp(recent.oled_error.data(), "Dev errors 15m: 1") == 0);
    const auto expired = state.current(bridge::RecentError::window_us);
    assert(std::strcmp(expired.device_error.data(), "none") == 0);
    assert(expired.device_error_count == 0);

    state.record("dev0", 0, "Session key rejected", bridge::RecentError::window_us);
    assert(state.current(2 * bridge::RecentError::window_us - 1).device_error_count == 1);
    assert(state.current(2 * bridge::RecentError::window_us).device_error_count == 0);
}

static void test_distinct_pairs_and_repeats()
{
    bridge::RecentError state;
    state.record("dev0", 0, "Session key rejected", 0);
    state.record("dev0", 0, "Session key rejected", 10);
    assert(state.current(10).device_error_count == 1);
    state.record("dev1", 1, "Session key rejected", 20);
    state.record("dev0", 0, "RX buffer overflow", 30);
    const auto three = state.current(30);
    assert(three.device_error_count == 3);
    assert(std::strcmp(three.oled_error.data(), "Dev errors 15m: 3") == 0);
    assert(std::strcmp(three.device_error.data(), "Device 0: RX buffer overflow") == 0);
    state.record("dev0", 0, "", 40);
    assert(state.current(40).device_error_count == 3);

    assert(state.current(bridge::RecentError::window_us + 9).device_error_count == 3);
    assert(state.current(bridge::RecentError::window_us + 10).device_error_count == 2);
    assert(state.current(bridge::RecentError::window_us + 20).device_error_count == 1);
    const auto expired = state.current(bridge::RecentError::window_us + 30);
    assert(expired.device_error_count == 0);
    assert(std::strcmp(expired.device_error.data(), "none") == 0);
}

static void test_order_and_normalization()
{
    bridge::RecentError state;
    state.record("dev2", 2, "  Invalid\t encrypted frame\r\n", 30);
    state.record("dev2", 2, "Invalid encrypted frame", 40);
    state.record("dev2", 2, "Invalid encrypted frame", 20);
    state.record("dev7", 7, "Session key rejected", 35);
    const auto recent = state.current(40);
    assert(recent.device_error_count == 2);
    assert(std::strcmp(recent.device_error.data(), "Device 2: Invalid encrypted frame") == 0);
    assert(state.current(bridge::RecentError::window_us + 35).device_error_count == 1);
    assert(state.current(bridge::RecentError::window_us + 40).device_error_count == 0);
}

static void test_many_distinct_errors()
{
    bridge::RecentError state;
    for (int i = 0; i < 128; ++i) {
        const std::string error = "Failure " + std::to_string(i);
        state.record("dev0", 0, error.c_str(), 0);
        state.record("dev0", 0, error.c_str(), 1);
    }
    const auto recent = state.current(1);
    assert(recent.device_error_count == 128);
    assert(std::strcmp(recent.oled_error.data(), "Dev errors 15m: 128") == 0);
    assert(state.current(bridge::RecentError::window_us).device_error_count == 128);
    assert(state.current(bridge::RecentError::window_us + 1).device_error_count == 0);

    const std::string long_error(1024, 'x');
    state.record("dev3", 3, long_error.c_str(), bridge::RecentError::window_us + 2);
    const auto message = state.current(bridge::RecentError::window_us + 2).device_error;
    assert(std::strlen(message.data()) == message.size() - 1);
    assert(message.back() == '\0');
}

static void test_device_identity_survives_slot_reuse()
{
    bridge::RecentError state;
    state.record("first-device", 0, "Session key rejected", 0);
    state.record("second-device", 0, "Session key rejected", 1);
    assert(state.current(1).device_error_count == 2);
    state.record("first-device", 7, "Session key rejected", 2);
    assert(state.current(2).device_error_count == 2);
    assert(std::strcmp(state.current(2).device_error.data(), "Device 7: Session key rejected") == 0);
}

int main()
{
    test_expiry();
    test_distinct_pairs_and_repeats();
    test_order_and_normalization();
    test_many_distinct_errors();
    test_device_identity_survives_slot_reuse();
}

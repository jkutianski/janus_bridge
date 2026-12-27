#include <cassert>
#include "boot_button.h"

int main()
{
    using Action = BootButton::Action;
    constexpr int64_t start = 1000000;
    BootButton button;
    assert(button.update(true, start) == Action::none);
    assert(button.update(true, start + BootButton::debounce_us) == Action::none);
    assert(button.update(false, start + 200000) == Action::none);
    assert(button.update(false, start + 249999) == Action::none);
    assert(button.update(false, start + 250000) == Action::short_press);
    assert(button.update(false, start + 300000) == Action::none);

    BootButton bounce;
    assert(bounce.update(true, start) == Action::none);
    assert(bounce.update(false, start + 10000) == Action::none);
    assert(bounce.update(true, start + 20000) == Action::none);
    assert(bounce.update(false, start + 30000) == Action::none);
    assert(bounce.update(false, start + 100000) == Action::none);
    assert(bounce.update(true, start + 200000) == Action::none);
    assert(bounce.update(true, start + 250000) == Action::none);
    assert(bounce.update(false, start + 300000) == Action::none);
    assert(bounce.update(true, start + 310000) == Action::none);
    assert(bounce.update(false, start + 320000) == Action::none);
    assert(bounce.update(false, start + 370000) == Action::short_press);
    assert(bounce.update(false, start + 420000) == Action::none);

    BootButton held;
    assert(held.update(true, start) == Action::none);
    assert(held.update(true, start + BootButton::debounce_us) == Action::none);
    assert(held.update(true, start + BootButton::reset_hold_us - 1) == Action::none);
    assert(held.update(true, start + BootButton::reset_hold_us) == Action::factory_reset);
    assert(held.update(true, start + BootButton::reset_hold_us + 100000) == Action::none);
    assert(held.update(false, start + BootButton::reset_hold_us + 200000) == Action::none);
    assert(held.update(false, start + BootButton::reset_hold_us + 250000) == Action::none);
    const int64_t next = start + BootButton::reset_hold_us + 500000;
    assert(held.update(true, next) == Action::none);
    assert(held.update(true, next + BootButton::debounce_us) == Action::none);
    assert(held.update(false, next + 100000) == Action::none);
    assert(held.update(false, next + 150000) == Action::short_press);

    BootButton near_threshold;
    assert(near_threshold.update(true, start) == Action::none);
    assert(near_threshold.update(true, start + BootButton::debounce_us) == Action::none);
    const int64_t release = start + BootButton::reset_hold_us - 1;
    assert(near_threshold.update(false, release) == Action::none);
    assert(near_threshold.update(false, release + BootButton::debounce_us) == Action::short_press);

    BootButton delayed_poll;
    assert(delayed_poll.update(true, start) == Action::none);
    assert(delayed_poll.update(true, start + BootButton::debounce_us) == Action::none);
    assert(delayed_poll.update(false, start + BootButton::reset_hold_us) == Action::none);
    assert(delayed_poll.update(false, start + BootButton::reset_hold_us + BootButton::debounce_us) ==
           Action::factory_reset);
    assert(delayed_poll.update(false, start + BootButton::reset_hold_us + 100000) == Action::none);

    using Gesture = BootGesture::Action;
    BootGesture single;
    assert(single.update(Action::short_press, start) == Gesture::none);
    assert(single.update(Action::none, start + BootGesture::double_press_us) == Gesture::none);
    assert(single.update(Action::none, start + BootGesture::double_press_us + 1) == Gesture::short_press);
    assert(single.update(Action::none, start + BootGesture::double_press_us + 2) == Gesture::none);
    BootGesture twice;
    assert(twice.update(Action::short_press, start) == Gesture::none);
    assert(twice.update(Action::short_press, start + BootGesture::double_press_us) == Gesture::double_press);
    assert(twice.update(Action::none, start + 2 * BootGesture::double_press_us) == Gesture::none);
    BootGesture separated;
    assert(separated.update(Action::short_press, start) == Gesture::none);
    assert(separated.update(Action::short_press, start + BootGesture::double_press_us + 1) == Gesture::short_press);
    assert(separated.update(Action::none, start + 2 * BootGesture::double_press_us + 2) == Gesture::short_press);
    BootGesture reset;
    assert(reset.update(Action::short_press, start) == Gesture::none);
    assert(reset.update(Action::factory_reset, start + 1) == Gesture::factory_reset);
    assert(reset.update(Action::none, start + 2 * BootGesture::double_press_us) == Gesture::none);
}

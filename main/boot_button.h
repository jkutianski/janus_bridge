#pragma once

#include <cstdint>

class BootButton {
public:
    enum class Action { none, short_press, factory_reset };
    static constexpr int64_t debounce_us = 50000;
    static constexpr int64_t reset_hold_us = 10000000;

    Action update(bool pressed, int64_t now_us)
    {
        if (pressed != raw_pressed_) {
            raw_pressed_ = pressed;
            changed_at_us_ = now_us;
        }
        if (raw_pressed_ != held_ && now_us - changed_at_us_ >= debounce_us) {
            held_ = raw_pressed_;
            if (held_) {
                hold_started_us_ = changed_at_us_;
                reset_triggered_ = false;
            } else if (!reset_triggered_) {
                return changed_at_us_ - hold_started_us_ >= reset_hold_us
                    ? Action::factory_reset : Action::short_press;
            }
        }
        if (held_ && raw_pressed_ && !reset_triggered_ &&
            now_us - hold_started_us_ >= reset_hold_us) {
            reset_triggered_ = true;
            return Action::factory_reset;
        }
        return Action::none;
    }

private:
    bool raw_pressed_ = false;
    bool held_ = false;
    bool reset_triggered_ = false;
    int64_t changed_at_us_ = 0;
    int64_t hold_started_us_ = 0;
};

class BootGesture {
public:
    enum class Action { none, short_press, double_press, factory_reset };
    static constexpr int64_t double_press_us = 1000000;

    Action update(BootButton::Action action, int64_t now_us)
    {
        if (action == BootButton::Action::factory_reset) {
            pending_ = false;
            return Action::factory_reset;
        }
        if (action == BootButton::Action::short_press) {
            if (pending_ && now_us - first_release_us_ <= double_press_us) {
                pending_ = false;
                return Action::double_press;
            }
            const bool previous = pending_;
            pending_ = true;
            first_release_us_ = now_us;
            return previous ? Action::short_press : Action::none;
        }
        if (pending_ && now_us - first_release_us_ > double_press_us) {
            pending_ = false;
            return Action::short_press;
        }
        return Action::none;
    }

private:
    bool pending_ = false;
    int64_t first_release_us_ = 0;
};

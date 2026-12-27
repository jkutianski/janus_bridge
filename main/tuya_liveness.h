#pragma once

#include <stdint.h>

class TuyaLiveness {
public:
    enum class Action { none, probe, timeout };
    static constexpr int64_t probe_interval_us = 20 * 1000 * 1000;
    static constexpr int64_t response_timeout_us = 30 * 1000 * 1000;

    void connected(int64_t now)
    {
        awaiting_ = true;
        deadline_ = now + response_timeout_us;
    }

    void response(int64_t now)
    {
        awaiting_ = false;
        deadline_ = now + probe_interval_us;
    }

    void probed(int64_t now)
    {
        awaiting_ = true;
        deadline_ = now + response_timeout_us;
    }

    Action poll(int64_t now) const
    {
        if (now < deadline_) return Action::none;
        return awaiting_ ? Action::timeout : Action::probe;
    }

private:
    int64_t deadline_ = 0;
    bool awaiting_ = false;
};

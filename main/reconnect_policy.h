#pragma once

#include <cstddef>
#include <cstdint>

template <size_t DeviceCount>
class ReconnectPolicy {
public:
    enum class Mode { baseline, jitter_limited };
    static constexpr int64_t retry_delay_us = 2000000;

    Mode mode() const { return mode_; }
    uint32_t generation() const { return generation_; }
    unsigned in_flight() const { return in_flight_; }

    bool set_mode(Mode mode)
    {
        if (mode == mode_) return true;
        if (in_flight_ != 0) return false;
        mode_ = mode;
        ++generation_;
        for (auto &deadline : deadlines_) deadline = 0;
        return true;
    }

    bool begin(size_t device, bool automatic, int64_t now_us, uint32_t jitter_ms)
    {
        if (device >= DeviceCount || busy_[device]) return false;
        if (mode_ == Mode::jitter_limited) {
            if (automatic) {
                if (deadlines_[device] == 0) {
                    deadlines_[device] = now_us + retry_delay_us + jitter_us(jitter_ms);
                    return false;
                }
                if (now_us < deadlines_[device]) return false;
            }
            if (in_flight_ != 0) return false;
        }
        busy_[device] = true;
        ++in_flight_;
        return true;
    }

    void finish(size_t device, bool success, int64_t now_us, uint32_t jitter_ms)
    {
        if (device >= DeviceCount || !busy_[device]) return;
        busy_[device] = false;
        --in_flight_;
        deadlines_[device] = mode_ == Mode::jitter_limited && !success
                                 ? now_us + retry_delay_us + jitter_us(jitter_ms)
                                 : 0;
    }

    void reset_deadline(size_t device)
    {
        if (device < DeviceCount) deadlines_[device] = 0;
    }

private:
    static int64_t jitter_us(uint32_t jitter_ms)
    {
        return static_cast<int64_t>(jitter_ms % 2001) * 1000;
    }

    Mode mode_ = Mode::baseline;
    uint32_t generation_ = 0;
    unsigned in_flight_ = 0;
    bool busy_[DeviceCount] = {};
    int64_t deadlines_[DeviceCount] = {};
};

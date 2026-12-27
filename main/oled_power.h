#pragma once

#include <cstdint>

namespace oled {

class Power {
public:
    bool update(int64_t now_us, bool commissioned, bool setup_active,
                uint32_t timeout_seconds, bool wake)
    {
        if (!initialized_ || !commissioned || !commissioned_ ||
            setup_active || timeout_seconds == 0 || wake) {
            active_since_us_ = now_us;
        }
        initialized_ = true;
        commissioned_ = commissioned;
        return !commissioned || setup_active || timeout_seconds == 0 ||
               now_us - active_since_us_ < static_cast<int64_t>(timeout_seconds) * 1000000;
    }

private:
    bool initialized_ = false;
    bool commissioned_ = false;
    int64_t active_since_us_ = 0;
};

} // namespace oled

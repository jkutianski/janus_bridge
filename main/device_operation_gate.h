#pragma once

#include <cstdint>
#include <mutex>

class DeviceOperationGate {
public:
    using Lock = std::unique_lock<std::recursive_mutex>;

    // Matter callbacks must not wait: the gate owner may be reporting to Matter.
    Lock try_acquire() { return Lock(mutex_, std::try_to_lock); }
    Lock acquire() { return Lock(mutex_); }

    // Socket generations are read or changed only while holding this gate.
    uint32_t generation() const { return generation_; }
    void invalidate_socket() { ++generation_; }

private:
    std::recursive_mutex mutex_;
    uint32_t generation_ = 0;
};

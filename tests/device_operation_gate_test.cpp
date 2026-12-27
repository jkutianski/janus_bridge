#include "device_operation_gate.h"

#include <atomic>
#include <cstdlib>
#include <future>
#include <memory>
#include <mutex>
#include <thread>

struct CodecLifetime {
    explicit CodecLifetime(std::atomic<int> &destroyed) : destroyed(destroyed) {}
    ~CodecLifetime() { ++destroyed; }
    std::atomic<int> &destroyed;
};

static void check(bool condition)
{
    if (!condition) std::abort();
}

int main()
{
    DeviceOperationGate gate;
    std::mutex matter_lock;
    std::atomic<int> destroyed{0};
    auto codec = std::make_unique<CodecLifetime>(destroyed);
    std::promise<void> receiving;
    std::promise<void> continue_receive;
    auto continue_future = continue_receive.get_future();

    matter_lock.lock();
    std::thread receive([&] {
        auto lock = gate.acquire();
        receiving.set_value();
        continue_future.wait();
        std::lock_guard<std::mutex> matter(matter_lock);
        check(static_cast<bool>(codec));
        check(destroyed == 0);
    });
    receiving.get_future().wait();
    continue_receive.set_value();

    auto edit = gate.try_acquire();
    check(!edit.owns_lock());
    DeviceOperationGate other_device;
    auto other = other_device.try_acquire();
    check(other.owns_lock());
    check(destroyed == 0);
    matter_lock.unlock();
    receive.join();

    auto edit_after_receive = gate.try_acquire();
    check(edit_after_receive.owns_lock());
    const uint32_t old_generation = gate.generation();
    gate.invalidate_socket();
    check(gate.generation() != old_generation);
    auto nested = gate.try_acquire();
    check(nested.owns_lock());
    codec.reset();
    check(destroyed == 1);
}

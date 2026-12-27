#include "recent_error.h"

#include <esp_timer.h>
#include <mutex>

namespace bridge {
namespace {

RecentError state;
std::mutex lock;

} // namespace

void record_error(const char *device_id, uint16_t device_index, const char *message)
{
    std::lock_guard<std::mutex> guard(lock);
    state.record(device_id, device_index, message, esp_timer_get_time());
}

RecentError::Snapshot recent_error()
{
    std::lock_guard<std::mutex> guard(lock);
    return state.current(esp_timer_get_time());
}

} // namespace bridge

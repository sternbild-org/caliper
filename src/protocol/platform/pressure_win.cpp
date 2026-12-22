// Windows gives each monitor one low-memory handle. Serialize reads with
// closure. If the handle is unavailable the synchronous probe still works.
#include "protocol/base/memory_pressure.h"
#include "protocol/platform/pressure_poller.h"
#include <windows.h>

namespace caliper_host {
MemoryPressureLevel pressure_detail::system_pressure() {
    HANDLE h = CreateMemoryResourceNotification(LowMemoryResourceNotification);
    if (!h) return MemoryPressureLevel::kNormal;
    int low_state = 0;
    const int ok = QueryMemoryResourceNotification(h, &low_state);
    CloseHandle(h);
    return (ok && low_state != 0) ? MemoryPressureLevel::kWarning : MemoryPressureLevel::kNormal;
}

struct MemoryPressureMonitor::Source {
    HANDLE handle = CreateMemoryResourceNotification(LowMemoryResourceNotification);
    WindowsPressureTracker tracker;
    pressure_detail::Poller poller;
    ~Source() { if (handle) CloseHandle(handle); }
};

MemoryPressureMonitor::MemoryPressureMonitor() : source_(std::make_shared<Source>()) {
    auto level = current_memory_pressure_level();
    if (source_->handle) {
        BOOL low = FALSE;
        if (QueryMemoryResourceNotification(source_->handle, &low)) {
            level = source_->tracker.update(low != FALSE);
        }
    }
    state_->level.store(static_cast<int>(level), std::memory_order_release);
    if (source_->handle) {
        source_->poller.start([this] {
            if (state_->alive.load(std::memory_order_acquire)) sample();
        });
    }
}

MemoryPressureLevel MemoryPressureMonitor::read_source() {
    BOOL low = FALSE;
    return source_->tracker.update(source_->handle &&
        QueryMemoryResourceNotification(source_->handle, &low) && low);
}

void MemoryPressureMonitor::stop_platform_source() {
    source_->poller.stop();
    std::lock_guard<std::mutex> lock(sample_mu_);
    if (source_->handle) CloseHandle(std::exchange(source_->handle, nullptr));
}
}  // namespace caliper_host

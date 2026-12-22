// The receiver writes each slot before publication. A snapshot keeps the
// allocation alive until the frame retires. A failed resize keeps the old slot.
#pragma once

#include "compute/device/device_adapter.h"
#include "compute/live/live_source.h"

namespace caliper_live {

struct NetDevice {
    caliper::device::DeviceAdapter* adapter;
    std::shared_ptr<void> handle;
};
inline NetDevice net_device(void* device, std::string& error) {
    auto* adapter = caliper::device::local_storage(error);
    return {adapter, adapter ? adapter->native_device(device, nullptr).handle : nullptr};
}

class NetBuffer {
public:
    bool allocate(const NetDevice& device, size_t bytes) {
        std::string error;
        auto next = device.adapter->allocate(bytes, device.handle.get(), error);
        if (!next) return false;
        kind_ = device.adapter->kind();
        buffer_ = std::move(next);
        return true;
    }
    explicit operator bool() const { return bool(buffer_); }
    void* data() const { return buffer_->host_pointer; }
    void describe(Snapshot& out, uint64_t bytes) const {
        out.borrow_host(data(), bytes);
        out.device = kind_;
        out.memory = buffer_->memory;
        out.memory.size = bytes;
        out.memory.read_only = true;  // the next write requires a free slot
    }

private:
    CaliperDeviceKind kind_ = CALIPER_DEV_CPU;
    std::unique_ptr<caliper::device::Segment> buffer_;
};

}  // namespace caliper_live

// The Linux receiver allocates host slots. Only the explicit test device refuses its second slot.
#pragma once

#include "compute/device/host/host.h"
#include "support/gpu_skip.h"

#include <cuda_runtime_api.h>

#include <atomic>
#include <memory>

namespace live_test {

class SnapshotHost final : public caliper::device::host::Host {
public:
    caliper::device::NativeDevice native_device(void* device, void* queue) const override {
        if (device != this) return Host::native_device(device, queue);
        return {count, 0, "snapshot slots"};
    }

    std::unique_ptr<caliper::device::Segment> allocate(uint64_t bytes, void* state, std::string& error) override {
        if (state == count.get() && ++*count == 2) return {};
        return Host::allocate(bytes, state, error);
    }

    const std::shared_ptr<std::atomic<unsigned>> count = std::make_shared<std::atomic<unsigned>>(0);
};

inline SnapshotHost& snapshot_host() {
    static SnapshotHost host;
    return host;
}

class SnapshotDevice {
public:
    SnapshotDevice() { *snapshot_host().count = 0; }
    bool has_gpu() const {
        int count = 0;
        return !caliper_test::force_no_gpu() && cudaGetDeviceCount(&count) == cudaSuccess && count > 0;
    }
    void* get() const { return &snapshot_host(); }
};

}  // namespace live_test

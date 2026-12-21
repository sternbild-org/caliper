#pragma once

#include <cstdint>
#include <memory>

namespace caliper::device {

// The handle describes the allocation that a backend can import. Its kind can
// differ from the tensor device, e.g. a device tensor on mapped host pages.
enum class ExternalKind : uint32_t { MetalBuffer, HostMemory, Win32Memory, MetalTexture, VulkanBuffer, DevicePointer };

struct ExternalSync {
    // A synchronous publisher has no outstanding work for the reader.
    enum Kind : uint32_t { Drained, MetalEvent, CudaStream } kind = Drained;
    void* object = nullptr;
    uint64_t value = 0;  // event value to wait for
};

struct ExternalMemory {
    // Plain host bytes require no native handle translation.
    ExternalKind kind = ExternalKind::HostMemory;
    void* handle = nullptr;
    uint64_t size = 0;             // allocation bytes, before any view offset
    uint32_t usage = 0;            // requested by the importer
    bool allow_copy = true;        // a backend can lack native import for this handle
    bool transient = false;        // call-scoped bytes require a copy before return
    bool read_only = false;        // protects producer inputs from storage writes
    const char* label = nullptr;
    // An import can outlive its caller. Keep the allocation until the last use.
    std::shared_ptr<void> owner;
    uint64_t surface = 0;  // only an imported image supplies a writable surface
};

}  // namespace caliper::device

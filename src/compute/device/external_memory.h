// Descriptors borrow handles from their owners. A native type tag identifies
// the protocol or structure before an importer interprets an opaque address.
// The caller keeps borrowed objects alive and serializes each transfer.
#pragma once

#include <cstdint>
#include <memory>

namespace caliper::device {

// The handle describes the allocation that a backend can import. Its kind can
// differ from the tensor device, e.g. a device tensor on mapped host pages.
// BEGIN generated memory kinds
enum class ExternalKind : uint32_t { HostMemory, NativeBuffer, BackendBuffer, NativeTexture };
// END generated memory kinds

struct ExternalSync {
    // A synchronous publisher has no outstanding work for the reader.
    // BEGIN generated sync kinds
    enum Kind : uint32_t { Drained, Event } kind = Drained;
    // END generated sync kinds
    void* object = nullptr;
    uint64_t value = 0;  // event value to wait for
    const void* handle_type = nullptr;  // no object for a complete publication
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
    const void* handle_type = nullptr;  // host bytes carry no native type
    const void* mapped = nullptr;       // a private object has no CPU address

    // The caller checks the full byte range before a CPU read.
    const uint8_t* host_at(uint64_t offset) const {
        const void* base = kind == ExternalKind::HostMemory ? handle : mapped;
        return base ? static_cast<const uint8_t*>(base) + offset : nullptr;
    }
};

}  // namespace caliper::device

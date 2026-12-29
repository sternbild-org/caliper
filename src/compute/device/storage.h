// Registered allocations of the producer, and the tensors that it reads in place.
// An allocation owns its pages until the last consumer of a view ends.
#pragma once

#include "compute/device/external_memory.h"
#include "compute/device/tensor_layout.h"

#include <array>
#include <string>
#include <vector>

namespace caliper::device {

struct AllocationInfo {
    void* host_base = nullptr;
    uint64_t device_base = 0;
    uint64_t allocation_bytes = 0;
    int device_ordinal = -1;  // unbound until registration
};

struct Allocation {
    virtual ~Allocation() = default;
    virtual const AllocationInfo& info() const = 0;
};

// DLPack strides count elements. An empty vector denotes contiguous storage.
struct TensorView {
    uint64_t data = 0;
    uint64_t byte_offset = 0;
    uint64_t byte_size = 0;
    int device_ordinal = -1;
    uint32_t dtype = CALIPER_PRODUCER_F32;
    std::vector<int64_t> shape;
    std::vector<int64_t> strides;
};

struct ViewRange {
    uint64_t address = 0;
    uint64_t logical_bytes = 0;
    uint64_t binding_bytes = 0;  // includes the last complete packed word
    uint64_t elements = 0;
};

// The capsule keeps the memory of the framework for as long as a pass can read it.
struct TensorImport {
    std::shared_ptr<void> capsule;
    TensorView view;
    ViewRange range;
};

// Final release can occur on any thread. The other calls come from one thread at a
// time. A drain of the device ends a graph capture, thus the caller selects a thread
// that captures none for synchronize, allocate, collect and close. close refuses live leases.
struct Storage {
    virtual ~Storage() = default;
    virtual int device_ordinal() const = 0;
    virtual const std::array<uint8_t, 16>& uuid() const = 0;
    virtual std::shared_ptr<Allocation> allocate(uint64_t bytes, uint64_t alignment, std::string* error) = 0;
    // Checks a tensor of any allocator: its layout, and that the device maps each byte of it.
    virtual bool resolve(const TensorView&, ViewRange*, std::string* error) = 0;
    virtual bool synchronize(std::string* error) = 0;
    virtual bool collect(std::string* error) = 0;
    virtual bool close(std::string* error) = 0;
};

}  // namespace caliper::device

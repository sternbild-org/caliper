// Registered producer allocations. The allocation owns its pages. A capsule
// keeps the allocation alive until its last consumer releases the view.
#pragma once

#include "compute/device/external_memory.h"
#include "compute/producer/caliper_producer.h"

#include <array>
#include <string>
#include <vector>

namespace caliper::device {

// Each successful import consumes its descriptor and sets it to -1. The
// exporter owns the buffer and closes all descriptors that remain.
struct PoolExport {
    int& memory;
    int& ready;
    int& done;
    uint64_t allocation_bytes;
    uint64_t buffer_bytes;
};

struct PoolMapping {
    virtual ~PoolMapping() = default;
    virtual uint64_t address() const = 0;
    virtual bool acquire(std::string* error) = 0;
    virtual bool release(std::string* error) = 0;
    virtual bool drain() = 0;
};

// One graphics allocation can back multiple tensors. Transfer ownership once
// per allocation, after the writer drains and before the next queue submits.
struct PoolSegment {
    virtual ~PoolSegment() = default;
    virtual ExternalMemory external() const = 0;
    virtual bool acquire(std::string* error) = 0;
    virtual bool release(std::string* error) = 0;
};

struct AllocationInfo {
    void* host_base = nullptr;
    uint64_t device_base = 0;
    uint64_t allocation_bytes = 0;
    uint64_t generation = 0;
    int device_ordinal = -1;  // unbound until registration
    std::array<uint8_t, 16> uuid{};  // device UUID in the graphics API
    std::shared_ptr<PoolSegment> segment;
};

struct Allocation {
    virtual ~Allocation() = default;
    virtual const AllocationInfo& info() const = 0;
};

// DLPack strides count elements. An empty vector denotes contiguous storage.
// A first import has no generation. All later imports must match that lease.
struct PoolView {
    uint64_t data = 0;
    uint64_t byte_offset = 0;
    uint64_t byte_size = 0;
    uint64_t generation = 0;
    int device_ordinal = -1;
    uint32_t dtype = CALIPER_PRODUCER_F32;
    std::vector<int64_t> shape;
    std::vector<int64_t> strides;
};

struct ViewRange {
    uint64_t byte_offset = 0;
    uint64_t logical_bytes = 0;
    uint64_t binding_bytes = 0;  // includes the last complete packed word
    uint64_t elements = 0;
};

struct PoolImport {
    std::shared_ptr<Allocation> owner;
    std::shared_ptr<void> capsule;
    PoolView view;
    ViewRange range;
};

// Final release can occur on any thread. Only the thread that opened storage
// can drain device work and collect retired pages. close refuses live leases.
struct Storage {
    virtual ~Storage() = default;
    virtual int device_ordinal() const = 0;
    virtual const std::array<uint8_t, 16>& uuid() const = 0;
    virtual std::shared_ptr<Allocation> allocate(uint64_t bytes, uint64_t alignment, std::string* error) = 0;
    virtual std::unique_ptr<PoolMapping> import_pool(PoolExport, std::string* error) = 0;
    virtual std::shared_ptr<Allocation> register_segment(uint64_t address, uint64_t bytes,
                                                        std::shared_ptr<PoolSegment>, std::string* error) = 0;
    virtual bool resolve(const PoolView&, std::shared_ptr<void> capsule, uint64_t alignment,
                         PoolImport*, std::string* error) = 0;
    virtual bool synchronize(std::string* error) = 0;
    virtual bool collect(std::string* error) = 0;
    virtual bool close(std::string* error) = 0;
};

}  // namespace caliper::device

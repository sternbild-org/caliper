// Private CUDA storage for the Linux producer. This header adds no public ABI.
#pragma once

#include "compute/device/storage.h"

namespace caliper_producer_linux {

using caliper::device::Allocation;
using caliper::device::AllocationInfo;
using caliper::device::PoolImport;
using caliper::device::PoolSegment;
using caliper::device::PoolView;
using caliper::device::ViewRange;

// This check reads only descriptors. The caller must establish the allocation's ownership first.
bool validate_cuda_view(const AllocationInfo& allocation, const PoolView& view,
                        uint64_t binding_alignment, ViewRange* range, std::string* error);

class CudaStorage;

class CudaAllocation final : public Allocation {
public:
    const AllocationInfo& info() const override { return info_; }

private:
    friend class CudaStorage;
    CudaAllocation(AllocationInfo info, std::shared_ptr<CudaStorage> storage);
    ~CudaAllocation() = default;
    AllocationInfo info_;
    std::shared_ptr<CudaStorage> storage_;
    CudaAllocation* retired_next_ = nullptr;
    bool registered_ = false;
};

class CudaStorage final : public caliper::device::Storage, public std::enable_shared_from_this<CudaStorage> {
public:
    static std::shared_ptr<CudaStorage> create(int device_ordinal, std::string* error);
    ~CudaStorage() override;
    CudaStorage(const CudaStorage&) = delete;
    CudaStorage& operator=(const CudaStorage&) = delete;

    std::unique_ptr<caliper::device::PoolMapping> import_pool(caliper::device::PoolExport,
                                                               std::string* error) override;
    int device_ordinal() const override;
    const std::array<uint8_t, 16>& uuid() const override;
    std::shared_ptr<Allocation> allocate(uint64_t logical_bytes, uint64_t host_alignment,
                                            std::string* error) override;
    // The caller verifies the segment's device, UUID and CUDA range before registration.
    std::shared_ptr<Allocation> register_segment(uint64_t cuda_base, uint64_t bytes,
                                                    std::shared_ptr<PoolSegment> segment,
                                                    std::string* error) override;
    bool resolve(const PoolView& view, std::shared_ptr<void> retained_capsule,
                 uint64_t binding_alignment, PoolImport* imported, std::string* error) override;
    bool synchronize(std::string* error) override;
    bool collect(std::string* error) override;
    bool close(std::string* error) override;
    uint64_t pending_bytes() const;
    size_t live_allocations() const;

    // These explicit CUDA copies support initialization and device visibility checks.
    // Tensor import never calls them.
    bool copy_from_host(const std::shared_ptr<Allocation>& allocation, uint64_t offset,
                        const void* source, uint64_t bytes, std::string* error);
    bool copy_to_host(const std::shared_ptr<Allocation>& allocation, uint64_t offset,
                      void* destination, uint64_t bytes, std::string* error);

private:
    struct Impl;
    explicit CudaStorage(std::unique_ptr<Impl> impl);
    void retire(CudaAllocation* allocation) noexcept;
    bool check_thread(std::string* error) const;
    bool range_available(uint64_t cuda_base, uint64_t bytes, std::string* error) const;
    bool check_copy(const std::shared_ptr<Allocation>& allocation, uint64_t offset,
                    uint64_t bytes, std::string* error) const;
    std::unique_ptr<Impl> impl_;
};

}  // namespace caliper_producer_linux

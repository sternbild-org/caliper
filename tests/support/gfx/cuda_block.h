#pragma once
// A CUDA allocation that another interface can import through its OS handle.
#include "compute/device/cuda/cuda_driver.h"

#include <cstddef>
#include <cstdint>

namespace caliper_test {

// The handle of this OS. platform/cuda_block_*.cpp implements it.
struct BlockExport {
    unsigned driver_type;      // CUmemAllocationHandleType
    uint32_t bridge_type;      // CALIPER_ALLOC_HANDLE_*
    void* attributes;          // for cuMemCreate
};
extern const BlockExport kBlockExport;
void* export_block(const caliper_host::cudadrv::VmmApi& vmm,
                   caliper_host::cudadrv::CUmemGenericAllocationHandle memory);  // null on failure
void close_block(void* handle);

// A cuMemCreate'd, granularity-padded, shareable, mapped+RW device allocation: the exact
// shape ExportablePool::alloc_block produces instrument-side, built here through the
// OPTIONAL VmmApi table so the test controls every byte.
struct CudaBlock {
    const caliper_host::cudadrv::VmmApi* vmm = nullptr;
    caliper_host::cudadrv::CUdeviceptr va = 0;
    caliper_host::cudadrv::CUmemGenericAllocationHandle mem = 0;
    size_t size = 0;
    void* os_handle = nullptr;
    bool mapped = false;
    bool ok = false;

    explicit CudaBlock(size_t min_bytes);
    ~CudaBlock();
};

// Vulkan, one CUDA device that matches it, and the optional VMM table of the driver.
bool blocks_ready();

}  // namespace caliper_test

// The import tests and the offscreen core use the same exportable CUDA allocation.
#include "support/gfx/cuda_block.h"

namespace cudadrv = caliper_host::cudadrv;

caliper_test::CudaBlock::CudaBlock(size_t min_bytes) : vmm(cudadrv::vmm_api()) {
    if (!vmm) return;
    cudadrv::MemAllocationProp prop{};
    prop.type                 = cudadrv::kMemAllocationTypePinned;
    prop.requestedHandleTypes = kBlockExport.driver_type;
    prop.location.type        = cudadrv::kMemLocationTypeDevice;
    prop.location.id          = 0;
    prop.win32HandleMetaData  = kBlockExport.attributes;
    size_t gran = 0;
    if (vmm->cuMemGetAllocationGranularity(&gran, &prop, cudadrv::kMemAllocGranularityMinimum) !=
            cudadrv::CUDA_SUCCESS || gran == 0) return;
    size = ((min_bytes + gran - 1) / gran) * gran;
    if (vmm->cuMemCreate(&mem, size, &prop, 0) != cudadrv::CUDA_SUCCESS) { mem = 0; return; }
    if (vmm->cuMemAddressReserve(&va, size, 0, 0, 0) != cudadrv::CUDA_SUCCESS) { va = 0; return; }
    mapped = vmm->cuMemMap(va, size, 0, mem, 0) == cudadrv::CUDA_SUCCESS;
    cudadrv::MemAccessDesc acc{};
    acc.location.type = cudadrv::kMemLocationTypeDevice;
    acc.location.id   = 0;
    acc.flags         = cudadrv::kMemAccessFlagsProtReadWrite;
    if (!mapped || vmm->cuMemSetAccess(va, size, &acc, 1) != cudadrv::CUDA_SUCCESS) return;
    os_handle = export_block(*vmm, mem);
    ok = os_handle != nullptr;
}

caliper_test::CudaBlock::~CudaBlock() {
    if (os_handle) close_block(os_handle);
    if (mapped) vmm->cuMemUnmap(va, size);
    if (va) vmm->cuMemAddressFree(va, size);
    if (mem) vmm->cuMemRelease(mem);
}

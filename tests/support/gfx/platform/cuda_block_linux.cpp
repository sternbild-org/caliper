#include "support/gfx/cuda_block.h"

#include <caliper/services/tensor_bridge_v1_2.h>

#include <unistd.h>

namespace caliper_test {
namespace cudadrv = caliper_host::cudadrv;

const BlockExport kBlockExport{cudadrv::kMemHandleTypePosixFd, CALIPER_ALLOC_HANDLE_OPAQUE_FD, nullptr};

void* export_block(const cudadrv::VmmApi& vmm, cudadrv::CUmemGenericAllocationHandle memory) {
    int fd = -1;
    return vmm.cuMemExportToShareableHandle(&fd, memory, kBlockExport.driver_type, 0) == cudadrv::CUDA_SUCCESS
               ? reinterpret_cast<void*>(intptr_t(fd)) : nullptr;
}

void close_block(void* handle) { close(int(reinterpret_cast<intptr_t>(handle))); }

}  // namespace caliper_test

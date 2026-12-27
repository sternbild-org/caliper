#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "support/gfx/cuda_block.h"

#include <caliper/services/tensor_bridge_v1_2.h>

#include <windows.h>

namespace caliper_test {
namespace cudadrv = caliper_host::cudadrv;
namespace {
// Hardware finding (driver 596.47): a WIN32-shareable cuMemCreate with
// null win32HandleMetaData is CUDA_ERROR_INVALID_VALUE — an exportable
// NT handle needs SECURITY_ATTRIBUTES (same fix as ExportablePool).
SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), nullptr, FALSE};
}  // namespace

const BlockExport kBlockExport{cudadrv::kMemHandleTypeWin32, CALIPER_ALLOC_HANDLE_OPAQUE_WIN32, &attributes};

void* export_block(const cudadrv::VmmApi& vmm, cudadrv::CUmemGenericAllocationHandle memory) {
    void* handle = nullptr;
    return vmm.cuMemExportToShareableHandle(&handle, memory, kBlockExport.driver_type, 0) == cudadrv::CUDA_SUCCESS
               ? handle : nullptr;
}

void close_block(void* handle) { CloseHandle(handle); }

}  // namespace caliper_test

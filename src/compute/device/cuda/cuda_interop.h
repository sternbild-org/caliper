// The platform half of the CUDA imports. Graphics exports an allocation or a
// timeline event as an OS handle, and the caller keeps that handle on each result.
#pragma once

#include "compute/device/cuda/cuda_driver.h"

namespace caliper::device {

// The description gives the size and the flags. The platform file adds the handle.
bool import_memory(void* handle, caliper_host::cudadrv::ExternalMemoryHandleDesc description,
                   caliper_host::cudadrv::CUexternalMemory* out);
bool import_timeline(void* handle, caliper_host::cudadrv::CUexternalSemaphore* out);

}  // namespace caliper::device

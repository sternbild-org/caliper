// The CUDA backend of the graphics layer runs compute programs as kernels in the
// script's context. A kernel takes device addresses, thus an import is in place.
#pragma once

#include "compute/device/device_adapter.h"
#include "compute/device/storage.h"
#include "compute/gfx/gfx.h"

namespace caliper_gfx {

// `storage` holds each buffer of the layer, which the host and a kernel both
// address. One thread at a time calls the storage and this backend.
std::unique_ptr<Backend> make_cuda_backend(std::shared_ptr<caliper::device::Storage> storage,
                                           std::shared_ptr<caliper::device::Kernels> kernels);

// The pages of a buffer that the layer created, null for an import. An output
// of the script can share them beyond the life of the buffer.
std::shared_ptr<caliper::device::Allocation> cuda_allocation(Backend& backend, Buffer buffer);

}  // namespace caliper_gfx

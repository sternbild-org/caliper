#include "compute/device/cuda/cuda_driver.h"
#include "compute/device/tests/stream.h"

namespace {
namespace cu = caliper_host::cudadrv;
using namespace caliper::device::tests;

std::shared_ptr<void> allocate(size_t bytes) {
    cu::CUdeviceptr data{};
    if (cu::host_api().cuMemAlloc(&data, bytes)) return {};
    return {reinterpret_cast<void*>(data), [](void* p) { cu::host_api().cuMemFree(uintptr_t(p)); }};
}

bool write_device(void* data, const void* source, size_t bytes) {
    // The driver can return before a copy from pageable memory reaches the device. The stream of the read is
    // nonblocking, thus only a wait for the default stream puts this write before that read.
    const auto& driver = cu::host_api();
    return !driver.cuMemcpyHtoD(uintptr_t(data), source, bytes) && !driver.cuStreamSynchronize(nullptr);
}

bool submit(void* destination, const void* data, size_t bytes, void* stream) {
    return !cu::host_api().cuMemcpyDtoDAsync(uintptr_t(destination), uintptr_t(data), bytes, stream);
}

const auto fixture = streams.emplace(CALIPER_DEV_CUDA, StreamFixture{allocate, write_device, submit});
}  // namespace

#include "support/gfx/picture_buffer.h"
#include "support/gfx/cuda_block.h"

#include <cuda_runtime_api.h>
#include <doctest/doctest.h>

#include <cstring>

namespace picture_test {

const CaliperDeviceKind device_kind = CALIPER_DEV_CUDA;

bool available() {
    int count = 0;
    return cudaGetDeviceCount(&count) == cudaSuccess && count > 0;
}

Buffer allocate(const std::vector<uint8_t>& bytes, bool private_storage, bool for_import) {
    // The bridge imports an opaque file descriptor. Both source kinds need an exportable block.
    if (for_import) {
        auto block = std::make_shared<caliper_test::CudaBlock>(bytes.size());
        REQUIRE(block->ok);
        void* data = reinterpret_cast<void*>(block->va);
        REQUIRE(cudaMemcpy(data, bytes.data(), bytes.size(), cudaMemcpyHostToDevice) == cudaSuccess);
        return {data, nullptr, block, block->os_handle, block->size, caliper_test::kBlockExport.bridge_type};
    }

    void* data = nullptr;
    // Managed storage exposes the same bytes to the CPU and GPU. A private tensor has no CPU view.
    if (private_storage) {
        REQUIRE(cudaMalloc(&data, bytes.size()) == cudaSuccess);
    } else {
        REQUIRE(cudaMallocManaged(&data, bytes.size()) == cudaSuccess);
    }
    std::shared_ptr<void> owner(data, [](void* ptr) { cudaFree(ptr); });
    REQUIRE(cudaMemcpy(data, bytes.data(), bytes.size(), cudaMemcpyHostToDevice) == cudaSuccess);
    return {data, private_storage ? nullptr : data, owner};
}

void write_shared(const CaliperTensor& out, const void* bytes, size_t size) {
    if (out.device == CALIPER_DEV_CPU) {
        std::memcpy(out.data, bytes, size);
    } else {
        REQUIRE(out.device == device_kind);
        REQUIRE(cudaMemcpy(out.data, bytes, size, cudaMemcpyHostToDevice) == cudaSuccess);
    }
}

}  // namespace picture_test

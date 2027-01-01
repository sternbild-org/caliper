// Test fixture: an instrument that shows CUDA memory. Each frame writes new values on the device and shows them through
// both paths of the tensor bridge: a device tensor, and an allocation that the renderer imports.
#include "device_tensor_view.h"

#include <caliper/caliper.hpp>

#include <cuda.h>
#include <cuda_runtime.h>
#include <unistd.h>

class DeviceTensorInstrument final : public caliper::Instrument {
public:
    bool on_init(caliper::Host& host) override {
        bridge_ = caliper::Bridge(host);
        const int64_t shape[] = {device_tensor::kHeight, device_tensor::kHalf, 4};
        tensor_.struct_size = sizeof(tensor_);
        tensor_.device = CALIPER_DEV_CUDA;
        tensor_.dtype = CALIPER_DT_U8;
        tensor_.ndim = 3;
        for (int i = 0; i < 3; ++i) tensor_.shape[i] = shape[i];
        tensor_.strides[0] = shape[1] * shape[2];
        tensor_.strides[1] = shape[2];
        tensor_.strides[2] = 1;
        return bridge_ && cudaMalloc(&memory_, kBytes) == cudaSuccess && import_block();
    }

    void on_frame(const caliper::Frame&) override {
        ++frame_;
        const auto left = device_tensor::pixels(0, frame_), right = device_tensor::pixels(1, frame_);
        cudaMemcpy(memory_, left.data(), kBytes, cudaMemcpyHostToDevice);
        cudaMemcpy(reinterpret_cast<void*>(address_), right.data(), kBytes, cudaMemcpyHostToDevice);
        // cudaMemcpy can return before the copy ends. The tensors name no stream, thus the writes must end here.
        cudaDeviceSynchronize();
        tensor_.data = memory_;
        if (!textures_[0]) for (auto& texture : textures_) texture = bridge_.texture_from_tensor(&tensor_);
        else bridge_.update_texture(textures_[0], &tensor_);
        CaliperTensor values = tensor_;
        values.data = nullptr;
        bridge_.update_texture_from_alloc(textures_[1], allocation_, 0, &values);
        auto* view = ImGui::GetForegroundDrawList();
        for (int half = 0; half < 2; ++half) {
            const float x = float(half * device_tensor::kHalf);
            view->AddImage(caliper::Bridge::imtex(textures_[half]), {x, 0},
                           {x + device_tensor::kHalf, float(device_tensor::kHeight)});
        }
    }

    void on_cleanup() override {
        for (const auto texture : textures_) bridge_.release_texture(texture);
        bridge_.release_allocation(allocation_);
        cuCtxSynchronize();
        cuMemUnmap(address_, block_bytes_);
        cuMemAddressFree(address_, block_bytes_);
        cuMemRelease(block_);
        cudaFree(memory_);
    }

private:
    static constexpr size_t kBytes = size_t(device_tensor::kHalf) * device_tensor::kHeight * 4;

    // Device memory with a handle of the OS, as the pool of an instrument makes it.
    bool import_block() {
        CUmemAllocationProp kind{};
        kind.type = CU_MEM_ALLOCATION_TYPE_PINNED;
        kind.requestedHandleTypes = CU_MEM_HANDLE_TYPE_POSIX_FILE_DESCRIPTOR;
        kind.location.type = CU_MEM_LOCATION_TYPE_DEVICE;
        CUmemAccessDesc access{};
        access.location = kind.location;
        access.flags = CU_MEM_ACCESS_FLAGS_PROT_READWRITE;
        size_t grain = 0;
        int handle = -1;
        if (cuMemGetAllocationGranularity(&grain, &kind, CU_MEM_ALLOC_GRANULARITY_MINIMUM)) return false;
        block_bytes_ = (kBytes + grain - 1) / grain * grain;
        if (cuMemCreate(&block_, block_bytes_, &kind, 0) ||
            cuMemAddressReserve(&address_, block_bytes_, 0, 0, 0) || cuMemMap(address_, block_bytes_, 0, block_, 0) ||
            cuMemSetAccess(address_, block_bytes_, &access, 1) ||
            cuMemExportToShareableHandle(&handle, block_, CU_MEM_HANDLE_TYPE_POSIX_FILE_DESCRIPTOR, 0)) return false;
        allocation_ = bridge_.import_allocation(reinterpret_cast<void*>(intptr_t(handle)), block_bytes_,
                                                CALIPER_ALLOC_HANDLE_OPAQUE_FD);
        close(handle);
        return allocation_ != 0;
    }

    caliper::Bridge bridge_;
    CaliperTensor tensor_{};
    void* memory_ = nullptr;
    CUmemGenericAllocationHandle block_{};
    CUdeviceptr address_{};
    size_t block_bytes_ = 0;
    CaliperAllocId allocation_ = 0;
    CaliperTextureId textures_[2]{};
    int frame_ = 0;
};

CALIPER_INSTRUMENT(DeviceTensorInstrument,
    .id       = "ai.caliperapp.test.device-tensor",
    .version  = "0.1.0",
    .name     = "Device Tensor",
    .summary  = "Test fixture: shows CUDA memory through both paths of the tensor bridge.",
    .tag      = "Test",
    .services = {CALIPER_UI_V1, CALIPER_TENSOR_BRIDGE_V1, CALIPER_TENSOR_BRIDGE_V1_2})

#pragma once
// A CUDA tensor and one real frame, for the cases of the Vulkan renderer with CUDA.
#include "compute/device/cuda/cuda_driver.h"
#include "support/gfx/backend.h"

#include <doctest/doctest.h>
#include <imgui.h>

#include <cstdint>
#include <string>

namespace caliper_test {
namespace cudadrv = caliper_host::cudadrv;

// A torch-shaped CUDA tensor over freshly uploaded host bytes.
struct CudaTensor {
    cudadrv::CUdeviceptr buf = 0;
    CaliperTensor t{};
    size_t bytes = 0;
    CudaTensor(const void* src, size_t n) : bytes(n) {
        const cudadrv::Api* cu = cudadrv::api();
        REQUIRE(cu->cuMemAlloc(&buf, n) == cudadrv::CUDA_SUCCESS);
        cu->cuMemcpyHtoD(buf, src, n);
        t.struct_size = sizeof(t);
        t.data = (void*)(uintptr_t)buf;
        t.device = CALIPER_DEV_CUDA;
    }
    ~CudaTensor() {
        vk_backend().renderer->device_update_wait();
        cudadrv::api()->cuCtxSynchronize();
        cudadrv::api()->cuMemFree(buf);
    }
    void f32(int w, int h) {
        t.dtype = CALIPER_DT_F32; t.ndim = 2;
        t.shape[0] = h; t.shape[1] = w; t.strides[0] = w; t.strides[1] = 1;
    }
    void u8(int w, int h, int channels) {
        t.dtype = CALIPER_DT_U8; t.ndim = 3;
        t.shape[0] = h; t.shape[1] = w; t.shape[2] = channels;
        t.strides[0] = (int64_t)w * channels; t.strides[1] = channels; t.strides[2] = 1;
    }
    void write(const void* src) { cudadrv::api()->cuMemcpyHtoD(buf, src, bytes); }
};

inline bool on_direct_path(caliper_host::HostRenderer* r) {
    return std::string(r->last_device_path()).rfind("direct-", 0) == 0;
}

// Draw `id` through the real frame loop, so a frame is genuinely in flight. 0 draws no texture.
inline void vk_draw_frame(caliper_host::HostRenderer* r, CaliperTextureId id) {
    r->new_frame();
    if (id) ImGui::GetBackgroundDrawList()->AddImage((ImTextureID)id, ImVec2(0, 0), ImVec2(64, 64));
    r->render(64, 64);
}

}  // namespace caliper_test

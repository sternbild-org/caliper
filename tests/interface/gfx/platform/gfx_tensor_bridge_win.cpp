// The pixel-exact tests of the tensor bridge on Vulkan: the CPU tensor cases of
// support/gfx/tensor_matrix.h on the staged path, which needs no CUDA, then the CUDA device paths
// and alloc_shared. The test thread owns the Vulkan fixture. The staged cases need an ICD. A CUDA
// case also needs a CUDA device with the UUID of the Vulkan device. Missing devices report a GPU skip.
#include "support/gfx/tensor_matrix.h"
#include "compute/device/cuda/cuda_driver.h"
#include <cmath>
#include <utility>

using caliper_test::vk_backend;
using caliper_test::vk_cuda_ready;

namespace {

struct VkEnv {
    bool ok = false;
    GLFWwindow* window = nullptr;
    ImGuiContext* imgui_ctx = nullptr;
    std::unique_ptr<HostRenderer> renderer;
    std::unique_ptr<TensorBridge> bridge;

    VkEnv() {
        if (!glfw_guard().ok) return;
        renderer = make_vulkan_renderer();
        glfwDefaultWindowHints();
        renderer->window_hints();                  // GLFW_NO_API
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        window = glfwCreateWindow(64, 64, "caliper_gfx_tests(vk)", nullptr, nullptr);
        if (!window) return;
        imgui_ctx = ImGui::CreateContext();
        ImGui::SetCurrentContext(imgui_ctx);
        if (!renderer->init(window)) {             // no Vulkan ICD -> skip
            ImGui::DestroyContext(imgui_ctx);
            glfwDestroyWindow(window);
            return;
        }
        bridge = std::make_unique<TensorBridge>(*renderer);
        ok = true;
    }
    ~VkEnv() {
        if (!ok) return;
        ImGui::SetCurrentContext(imgui_ctx);
        bridge.reset();
        renderer->shutdown();
        ImGui::DestroyContext(imgui_ctx);
        glfwDestroyWindow(window);
    }
};

VkEnv& vk_env() { static VkEnv e; return e; }

}  // namespace

namespace caliper_test {
bool vulkan_available() { return vk_env().ok; }
Backend vk_backend() {
    Backend b;
    b.bridge = vk_env().bridge.get();
    b.renderer = vk_env().renderer.get();
    HostRenderer* r = b.renderer;
    b.readback = [r](CaliperTextureId id, int w, int h) {
        return r->debug_readback_rgba8(id, w, h);   // renderer copies the VkImage out
    };
    return b;
}

// CUDA device tests need a current context to allocate source buffers. On a
// single-GPU box device 0 IS the renderer's UUID-paired device, and the primary
// context is process-global, so retaining it here yields the same context the
// renderer's interop uses. Multi-GPU -> skip (can't assume which device pairs).
bool vk_cuda_ready() {
    if (!vk_env().ok) return false;
    if (vk_env().renderer->interop_device() != CALIPER_DEV_CUDA) return false;
    const cudadrv::Api* cu = cudadrv::api();
    if (!cu || !cu->cuMemAlloc) return false;
    int n = 0;
    if (cu->cuDeviceGetCount(&n) != cudadrv::CUDA_SUCCESS || n != 1) return false;
    static cudadrv::CUcontext ctx = nullptr;
    if (!ctx && cu->cuDevicePrimaryCtxRetain(&ctx, 0) != cudadrv::CUDA_SUCCESS) return false;
    cu->cuCtxSetCurrent(ctx);
    return true;
}

}  // namespace

// Keeps a test's device updates on the buffer path, the rung below direct.
struct ForceBufferPath {
    ForceBufferPath() { vk_env().renderer->debug_force_buffer_path(true); }
    ~ForceBufferPath() { vk_env().renderer->debug_force_buffer_path(false); }
};

// ---- CPU-staged matrix (portable: runs on any Vulkan ICD, no CUDA) ----------
TEST_CASE("gfx/Vulkan: 4x4 f32 ramp mapped through viridis is pixel-exact (staged)") {
    if (!vk_env().ok) CALIPER_SKIP_NO_GPU("no Vulkan ICD");
    Backend bk = vk_backend(); mat_f32_viridis(bk);
}
TEST_CASE("gfx/Vulkan: f32 mapped through magma and RdBu is pixel-exact (staged)") {
    if (!vk_env().ok) CALIPER_SKIP_NO_GPU("no Vulkan ICD");
    Backend bk = vk_backend(); mat_f32_magma_rdbu(bk);
}
TEST_CASE("gfx/Vulkan: 2x3 u8 direct (C=1,3,4) expands pixel-exact (staged)") {
    if (!vk_env().ok) CALIPER_SKIP_NO_GPU("no Vulkan ICD");
    Backend bk = vk_backend(); mat_u8_direct(bk);
}
TEST_CASE("gfx/Vulkan: update_texture changes the pixels on the GPU (staged)") {
    if (!vk_env().ok) CALIPER_SKIP_NO_GPU("no Vulkan ICD");
    Backend bk = vk_backend(); mat_update(bk);
}
TEST_CASE("gfx/Vulkan: invalid tensors return id 0") {
    if (!vk_env().ok) CALIPER_SKIP_NO_GPU("no Vulkan ICD");
    Backend bk = vk_backend(); mat_invalid(bk);
}

// ---- CUDA device paths (hardware-gated: needs a UUID-paired CUDA device) -----
TEST_CASE("gfx/Vulkan+CUDA: device f32+LUT takes the compute path, pixel-exact") {
    if (!vk_env().ok) CALIPER_SKIP_NO_GPU("no Vulkan ICD");
    if (!vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    Backend bk = vk_backend();
    ForceBufferPath buffer_path;
    const cudadrv::Api* cu = cudadrv::api();

    for (auto wh : {std::pair<int,int>{4, 4}, {5, 3}, {17, 9}}) {   // non-16-multiple edges
        const int w = wh.first, h = wh.second, n = w * h;
        std::vector<float> data(n);
        for (int i = 0; i < n; ++i) data[i] = (float)i;
        const float vmin = 0.0f, vmax = (float)(n - 1);

        cudadrv::CUdeviceptr buf = 0;
        REQUIRE(cu->cuMemAlloc(&buf, (size_t)n * sizeof(float)) == cudadrv::CUDA_SUCCESS);
        cu->cuMemcpyHtoD(buf, data.data(), (size_t)n * sizeof(float));

        CaliperTensor t{};
        t.struct_size = sizeof(t); t.data = (void*)(uintptr_t)buf; t.dtype = CALIPER_DT_F32;
        t.ndim = 2; t.shape[0] = h; t.shape[1] = w; t.strides[0] = w; t.strides[1] = 1;
        t.device = CALIPER_DEV_CUDA;

        CaliperTextureId id = bk.bridge->texture_from_tensor_mapped(
            &t, CALIPER_CMAP_VIRIDIS, vmin, vmax, 0);
        REQUIRE(id != 0);
        CHECK(std::string(bk.renderer->last_device_path()) == "compute");

        std::vector<uint8_t> ref((size_t)n * 4);
        map_f32_to_rgba8(data.data(), w, h, colormap_lut(CALIPER_CMAP_VIRIDIS),
                         vmin, vmax, ref.data());
        CHECK(bk.readback(id, w, h) == ref);
        bk.bridge->release_texture(id);
        cu->cuMemFree(buf);
    }
}

// V4 pipelining stress: several device updates enqueued back-to-back with NO
// readback between them, so successive chains (CUDA copy -> Vulkan pass) are
// actually in flight together and ordered only by the texture's timeline
// semaphore (retire + signal/wait). The final readback must equal the LAST
// write byte-for-byte — a torn or reordered chain would surface a stale mix.
TEST_CASE("gfx/Vulkan+CUDA: burst updates pipeline in order, final frame pixel-exact") {
    if (!vk_env().ok) CALIPER_SKIP_NO_GPU("no Vulkan ICD");
    if (!vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    Backend bk = vk_backend();
    ForceBufferPath buffer_path;
    const cudadrv::Api* cu = cudadrv::api();

    const int w = 17, h = 9, n = w * h;   // non-16-multiple edge sizes
    cudadrv::CUdeviceptr buf = 0;
    REQUIRE(cu->cuMemAlloc(&buf, (size_t)n * sizeof(float)) == cudadrv::CUDA_SUCCESS);

    CaliperTensor t{};
    t.struct_size = sizeof(t); t.data = (void*)(uintptr_t)buf; t.dtype = CALIPER_DT_F32;
    t.ndim = 2; t.shape[0] = h; t.shape[1] = w; t.strides[0] = w; t.strides[1] = 1;
    t.device = CALIPER_DEV_CUDA;

    // Create with generation 0, then burst 8 more generations without reading.
    std::vector<float> data(n);
    auto fill = [&](int gen) {
        for (int i = 0; i < n; ++i) data[i] = (float)((i * 7 + gen * 13) % n);
        cu->cuMemcpyHtoD(buf, data.data(), (size_t)n * sizeof(float));
    };
    fill(0);
    CaliperTextureId id = bk.bridge->texture_from_tensor_mapped(
        &t, CALIPER_CMAP_VIRIDIS, 0.0f, (float)(n - 1), 0);
    REQUIRE(id != 0);
    for (int gen = 1; gen <= 8; ++gen) {
        fill(gen);
        REQUIRE(bk.bridge->update_texture(id, &t));
    }
    CHECK(std::string(bk.renderer->last_device_path()) == "compute");

    // fill(8) is the last write; the readback retires the whole chain.
    std::vector<uint8_t> ref((size_t)n * 4);
    map_f32_to_rgba8(data.data(), w, h, colormap_lut(CALIPER_CMAP_VIRIDIS),
                     0.0f, (float)(n - 1), ref.data());
    CHECK(bk.readback(id, w, h) == ref);
    bk.bridge->release_texture(id);
    cu->cuMemFree(buf);
}

namespace {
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
        vk_env().renderer->device_update_wait();
        cudadrv::api()->cuCtxSynchronize();
        cudadrv::api()->cuMemFree(buf);
    }
    void f32(int w, int h) {
        t.dtype = CALIPER_DT_F32; t.ndim = 2;
        t.shape[0] = h; t.shape[1] = w; t.strides[0] = w; t.strides[1] = 1;
    }
    void rgba8(int w, int h) {
        t.dtype = CALIPER_DT_U8; t.ndim = 3;
        t.shape[0] = h; t.shape[1] = w; t.shape[2] = 4;
        t.strides[0] = (int64_t)w * 4; t.strides[1] = 4; t.strides[2] = 1;
    }
    void write(const void* src) { cudadrv::api()->cuMemcpyHtoD(buf, src, bytes); }
};

bool on_direct_path(HostRenderer* r) {
    return std::string(r->last_device_path()).rfind("direct-", 0) == 0;
}

// Draw `id` through the real frame loop, so a frame is genuinely in flight.
void vk_draw_frame(HostRenderer* r, CaliperTextureId id) {
    r->new_frame();
    ImGui::GetBackgroundDrawList()->AddImage((ImTextureID)id, ImVec2(0, 0), ImVec2(64, 64));
    r->render(64, 64);
}
}  // namespace

// Direct path: the kernel's output against the CPU reference, on the inputs where a
// float pipeline can differ: rounding boundaries, NaN, infinities, denormals,
// signed zero, and degenerate or inverted ranges. Contraction would fail here.
TEST_CASE("gfx/Vulkan+CUDA: direct f32 is byte-exact on edge values and ranges") {
    if (!vk_env().ok) CALIPER_SKIP_NO_GPU("no Vulkan ICD");
    if (!vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    Backend bk = vk_backend();

    const int w = 257, h = 129, n = w * h;   // non-16-multiple edges, both ways
    std::vector<float> data(n);
    const float inf = std::numeric_limits<float>::infinity();
    const float specials[] = {std::numeric_limits<float>::quiet_NaN(), inf, -inf, 0.0f, -0.0f,
                              std::numeric_limits<float>::denorm_min(),
                              -std::numeric_limits<float>::denorm_min(),
                              std::numeric_limits<float>::min(),
                              std::numeric_limits<float>::max(),
                              std::numeric_limits<float>::lowest()};
    uint32_t rng = 12345;
    for (int i = 0; i < n; ++i) {
        if (i < 10) { data[i] = specials[i]; continue; }
        rng = rng * 1664525u + 1013904223u;
        if (i % 3 == 0) {
            // Either side of each index's rounding boundary, (k+0.5)/255.
            const float b = (((float)(rng >> 24) + 0.5f) / 255.0f);
            data[i] = (i % 2) ? std::nextafter(b, 2.0f) : std::nextafter(b, -1.0f);
        } else if (i % 3 == 1) {
            data[i] = (float)(rng >> 8) / 16777216.0f;
        } else {
            std::memcpy(&data[i], &rng, 4);   // any bit pattern
        }
    }
    CudaTensor src(data.data(), data.size() * sizeof(float));
    src.f32(w, h);

    const struct { float vmin, vmax; } ranges[] = {
        {0.f, 1.f}, {-3.5f, 7.25f}, {2.f, 2.f}, {1.f, 0.f}, {0.f, 1e-30f}, {-inf, inf}, {0.f, inf}};
    for (const auto& r : ranges) {
        CaliperTextureId id = bk.bridge->texture_from_tensor_mapped(
            &src.t, CALIPER_CMAP_VIRIDIS, r.vmin, r.vmax, 0);
        REQUIRE(id != 0);
        CHECK(std::string(bk.renderer->last_device_path()) == "direct-cmap");
        std::vector<uint8_t> ref((size_t)n * 4);
        map_f32_to_rgba8(data.data(), w, h, colormap_lut(CALIPER_CMAP_VIRIDIS),
                         r.vmin, r.vmax, ref.data());
        CHECK(bk.readback(id, w, h) == ref);
        bk.bridge->release_texture(id);
    }
}

TEST_CASE("gfx/Vulkan+CUDA: direct u8 RGBA is byte-exact; other channel counts still work") {
    if (!vk_env().ok) CALIPER_SKIP_NO_GPU("no Vulkan ICD");
    if (!vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    Backend bk = vk_backend();

    const int w = 33, h = 17;
    std::vector<uint8_t> rgba((size_t)w * h * 4);
    for (size_t i = 0; i < rgba.size(); ++i) rgba[i] = (uint8_t)(i * 31 + 7);
    CudaTensor src(rgba.data(), rgba.size());
    src.rgba8(w, h);
    CaliperTextureId id = bk.bridge->texture_from_tensor(&src.t, 0);
    REQUIRE(id != 0);
    CHECK(std::string(bk.renderer->last_device_path()) == "direct-blit");
    CHECK(bk.readback(id, w, h) == rgba);
    bk.bridge->release_texture(id);
}

// Frames really in flight while kernels write: every update is followed by a
// frame that samples the image, and the next update must wait for it. A
// deadlock between frame and stream hangs here; a lost ordering fails the bytes.
TEST_CASE("gfx/Vulkan+CUDA: direct updates interleaved with frames stay in order") {
    if (!vk_env().ok) CALIPER_SKIP_NO_GPU("no Vulkan ICD");
    if (!vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    Backend bk = vk_backend();

    const int w = 512, h = 300, n = w * h;
    std::vector<float> data(n);
    const auto fill = [&](int gen) {
        for (int i = 0; i < n; ++i) data[i] = (float)((i + gen * 97) % 251);
    };
    fill(0);
    CudaTensor src(data.data(), data.size() * sizeof(float));
    src.f32(w, h);
    CaliperTextureId id = bk.bridge->texture_from_tensor_mapped(
        &src.t, CALIPER_CMAP_MAGMA, 0.f, 250.f, 0);
    REQUIRE(id != 0);
    for (int gen = 1; gen <= 120; ++gen) {
        fill(gen);
        src.write(data.data());
        REQUIRE(bk.bridge->update_texture(id, &src.t));
        REQUIRE(on_direct_path(bk.renderer));
        vk_draw_frame(bk.renderer, id);
        if (gen % 3 == 0) {   // and several updates inside one frame
            REQUIRE(bk.bridge->update_texture(id, &src.t));
            REQUIRE(bk.bridge->update_texture(id, &src.t));
        }
    }
    std::vector<uint8_t> ref((size_t)n * 4);
    map_f32_to_rgba8(data.data(), w, h, colormap_lut(CALIPER_CMAP_MAGMA), 0.f, 250.f, ref.data());
    CHECK(bk.readback(id, w, h) == ref);
    bk.bridge->release_texture(id);
}

// The direct path's second image: the id an instrument holds never changes, and what a frame
// actually draws, read back from the draw list, is always the newest write. A
// frame left drawing the old image would show training one update behind.
TEST_CASE("gfx/Vulkan+CUDA: frames draw the newest image, under a stable id") {
    if (!vk_env().ok) CALIPER_SKIP_NO_GPU("no Vulkan ICD");
    if (!vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    Backend bk = vk_backend();

    const int w = 64, h = 48, n = w * h;
    std::vector<float> data(n);
    const auto fill = [&](int gen) {
        for (int i = 0; i < n; ++i) data[i] = (float)((i + gen * 53) % 251);
    };
    fill(0);
    CudaTensor src(data.data(), data.size() * sizeof(float));
    src.f32(w, h);
    CaliperTextureId id = bk.bridge->texture_from_tensor_mapped(
        &src.t, CALIPER_CMAP_VIRIDIS, 0.f, 250.f, 0);
    REQUIRE(id != 0);
    vk_draw_frame(bk.renderer, id);

    std::set<uint64_t> drawn_sets;
    for (int gen = 1; gen <= 6; ++gen) {
        fill(gen);
        src.write(data.data());
        REQUIRE(bk.bridge->update_texture(id, &src.t));
        REQUIRE(on_direct_path(bk.renderer));
        vk_draw_frame(bk.renderer, id);

        ImDrawData* dd = ImGui::GetDrawData();
        REQUIRE(dd != nullptr);
        uint64_t drawn = 0;
        for (ImDrawList* list : dd->CmdLists)
            for (const ImDrawCmd& cmd : list->CmdBuffer)
                if (cmd.TexRef._TexData == nullptr && cmd.ElemCount > 0)
                    drawn = (uint64_t)cmd.TexRef._TexID;
        REQUIRE(drawn != 0);
        drawn_sets.insert(drawn);

        std::vector<uint8_t> ref((size_t)n * 4);
        map_f32_to_rgba8(data.data(), w, h, colormap_lut(CALIPER_CMAP_VIRIDIS),
                         0.f, 250.f, ref.data());
        CHECK(bk.readback(drawn, w, h) == ref);   // what the frame drew
        CHECK(bk.readback(id, w, h) == ref);      // what the instrument's id names
    }
    CHECK(drawn_sets.size() == 2);   // the two images really did trade places
    bk.bridge->release_texture(id);
}

// One texture, every writer in turn: each must order after the last and leave
// the image readable, whichever layout and timeline value it finds.
TEST_CASE("gfx/Vulkan+CUDA: direct, buffer and CPU-staged updates mix on one texture") {
    if (!vk_env().ok) CALIPER_SKIP_NO_GPU("no Vulkan ICD");
    if (!vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    Backend bk = vk_backend();

    const int w = 64, h = 48, n = w * h;
    std::vector<float> data(n);
    const auto fill = [&](int gen) {
        for (int i = 0; i < n; ++i) data[i] = (float)((i * 3 + gen * 41) % 251);
    };
    fill(0);
    CudaTensor src(data.data(), data.size() * sizeof(float));
    src.f32(w, h);
    CaliperTextureId id = bk.bridge->texture_from_tensor_mapped(
        &src.t, CALIPER_CMAP_VIRIDIS, 0.f, 250.f, 0);
    REQUIRE(id != 0);
    const auto expect_current = [&]() {
        std::vector<uint8_t> ref((size_t)n * 4);
        map_f32_to_rgba8(data.data(), w, h, colormap_lut(CALIPER_CMAP_VIRIDIS),
                         0.f, 250.f, ref.data());
        CHECK(bk.readback(id, w, h) == ref);
    };
    expect_current();

    int gen = 0;
    for (int round = 0; round < 6; ++round) {
        // Direct, then buffer with no readback between them: only ordering saves it.
        fill(++gen); src.write(data.data());
        REQUIRE(bk.bridge->update_texture(id, &src.t));
        CHECK(on_direct_path(bk.renderer));
        {
            ForceBufferPath buffer_path;
            fill(++gen); src.write(data.data());
            bk.renderer->device_update_wait();
            REQUIRE(bk.bridge->update_texture(id, &src.t));
            CHECK(std::string(bk.renderer->last_device_path()) == "compute");
        }
        // Buffer, then direct: the kernel waits for the Vulkan pass.
        REQUIRE(bk.bridge->update_texture(id, &src.t));
        CHECK(on_direct_path(bk.renderer));
        vk_draw_frame(bk.renderer, id);
        expect_current();

        // CPU-staged, then direct.
        fill(++gen);
        CaliperTensor cpu = src.t;
        cpu.data = data.data();
        cpu.device = CALIPER_DEV_CPU;
        REQUIRE(bk.bridge->update_texture(id, &cpu));
        expect_current();
        fill(++gen); src.write(data.data());
        REQUIRE(bk.bridge->update_texture(id, &src.t));
        CHECK(on_direct_path(bk.renderer));
        expect_current();
    }
    bk.bridge->release_texture(id);
}

// The kernel runs in torch's context, where a bad read poisons training, so a
// tensor that does not match its texture must never reach it.
TEST_CASE("gfx/Vulkan+CUDA: direct refuses tensors it cannot read safely") {
    if (!vk_env().ok) CALIPER_SKIP_NO_GPU("no Vulkan ICD");
    if (!vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    HostRenderer* r = vk_env().renderer.get();
    const uint32_t* lut = colormap_lut(CALIPER_CMAP_VIRIDIS);
    const cudadrv::Api* cu = cudadrv::api();

    const int w = 32, h = 32, n = w * h;
    std::vector<float> data(n, 1.f);
    CudaTensor src(data.data(), data.size() * sizeof(float));
    src.f32(w, h);
    uint64_t tex = r->tex_create_rgba8(w, h);
    REQUIRE(tex != 0);

    // A sound tensor takes the direct path, so the refusals below mean something.
    REQUIRE(r->tex_update_from_device(tex, src.t, lut, 0.f, 1.f));
    CHECK(on_direct_path(r));

    const auto refused = [&](const CaliperTensor& t) {
        r->tex_update_from_device(tex, t, lut, 0.f, 1.f);
        CHECK_FALSE(on_direct_path(r));
        r->device_update_wait();
        // The context must still be healthy, or torch would be dead too.
        CHECK(cu->cuCtxSynchronize() == cudadrv::CUDA_SUCCESS);
    };
    CaliperTensor smaller = src.t;   // smaller than the texture
    smaller.shape[0] = h / 2; smaller.shape[1] = w / 2;
    smaller.strides[0] = w / 2;
    refused(smaller);
    CaliperTensor bad_stride = src.t;
    bad_stride.strides[1] = 0;
    refused(bad_stride);
    CaliperTensor negative = src.t;
    negative.strides[0] = -w;
    refused(negative);
    CaliperTensor misaligned = src.t;
    misaligned.data = (void*)(src.buf + 1);
    misaligned.shape[0] = h - 1;
    refused(misaligned);

    // A tensor running past its allocation is refused outright.
    CaliperTensor too_long = src.t;
    too_long.strides[0] = w * 4;
    CHECK_FALSE(r->tex_update_from_device(tex, too_long, lut, 0.f, 1.f));
    r->tex_release(tex);
}

// Release must wait out a kernel on CUDA's stream, which vkQueueWaitIdle cannot.
TEST_CASE("gfx/Vulkan+CUDA: releasing a texture straight after a direct update is safe") {
    if (!vk_env().ok) CALIPER_SKIP_NO_GPU("no Vulkan ICD");
    if (!vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    Backend bk = vk_backend();

    const int w = 1024, h = 1024, n = w * h;
    std::vector<float> data(n, 0.5f);
    CudaTensor src(data.data(), data.size() * sizeof(float));
    src.f32(w, h);
    for (int i = 0; i < 40; ++i) {
        CaliperTextureId id = bk.bridge->texture_from_tensor_mapped(
            &src.t, CALIPER_CMAP_VIRIDIS, 0.f, 1.f, 0);
        REQUIRE(id != 0);
        REQUIRE(bk.bridge->update_texture(id, &src.t));
        bk.bridge->release_texture(id);
    }
    CHECK(cudadrv::api()->cuCtxSynchronize() == cudadrv::CUDA_SUCCESS);
}

// The direct-image table must resolve on any driver new enough for interop, or
// the renderer silently stays on the buffer path. Struct sizes pin the hand
// transcriptions of cuda.h's ABI.
TEST_CASE("gfx/Vulkan+CUDA: direct-image driver table resolves") {
    if (!vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    CHECK(cudadrv::direct_api() != nullptr);
    CHECK(sizeof(cudadrv::Array3dDescriptor) == 40);
    CHECK(sizeof(cudadrv::ExternalMemoryMipmappedArrayDesc) == 120);
    CHECK(sizeof(cudadrv::ResourceDesc) == 144);
    CHECK(sizeof(cudadrv::ExternalSemaphoreWaitParams) == 144);
}

TEST_CASE("gfx/Vulkan+CUDA: alloc_shared is device-backed and zero-copy, pixel-exact") {
    if (!vk_env().ok) CALIPER_SKIP_NO_GPU("no Vulkan ICD");
    if (!vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    Backend bk = vk_backend();
    ForceBufferPath buffer_path;
    const cudadrv::Api* cu = cudadrv::api();

    const int W = 8, H = 8, n = W * H;
    int64_t shape[2] = {H, W};
    CaliperTensor out{};
    CaliperTextureId tex = 0;
    REQUIRE(bk.bridge->alloc_shared(CALIPER_DT_F32, 2, shape, &out, &tex));
    REQUIRE(tex != 0);
    REQUIRE(out.data != nullptr);
    CHECK(out.device == CALIPER_DEV_CUDA);          // literal zero-copy: device-backed

    // The instrument's kernels would write out.data (a CUDA device ptr) in place;
    // stand in with a host->device copy. alloc_shared f32 defaults vmin=0,vmax=1.
    std::vector<float> data(n);
    for (int i = 0; i < n; ++i) data[i] = (float)i / (float)(n - 1);
    cu->cuMemcpyHtoD((cudadrv::CUdeviceptr)(uintptr_t)out.data,
                     data.data(), (size_t)n * sizeof(float));

    REQUIRE(bk.bridge->update_texture(tex, &out));
    CHECK(std::string(bk.renderer->last_device_path()) == "compute");   // no D2D, then colormap

    std::vector<uint8_t> ref((size_t)n * 4);
    map_f32_to_rgba8(data.data(), W, H, colormap_lut(CALIPER_CMAP_VIRIDIS), 0.0f, 1.0f, ref.data());
    CHECK(bk.readback(tex, W, H) == ref);
    bk.bridge->free_shared(tex);
}

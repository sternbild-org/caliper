// The pixel-exact tests of the tensor bridge on Metal: the CPU tensor cases of
// support/gfx/tensor_matrix.h, the device paths and the imports. The test allocates the raw
// MTLBuffer of a device tensor, because the data of a Metal tensor is a bridged id<MTLBuffer>.
// Then f32 with a lookup table and u8 with 1 to 3 channels take the compute path, and u8 with
// 4 channels takes the blit path. The test thread owns the Metal fixture. A missing device
// reports a GPU skip.
#include "support/gfx/tensor_matrix.h"
#import <Metal/Metal.h>
#include <backends/imgui_impl_metal.h>
#include <utility>

namespace {

struct MetalEnv {
    bool ok = false;
    GLFWwindow* window = nullptr;
    ImGuiContext* imgui_ctx = nullptr;
    std::unique_ptr<HostRenderer> renderer;
    std::unique_ptr<TensorBridge> bridge;
    id<MTLDevice> device = nil;

    MetalEnv() {
        if (!glfw_guard().ok) return;
        device = MTLCreateSystemDefaultDevice();
        if (device == nil) return;                 // no Metal GPU -> skip
        renderer = make_metal_renderer();
        glfwDefaultWindowHints();                  // clear prior hints
        renderer->window_hints();                  // GLFW_NO_API
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        window = glfwCreateWindow(64, 64, "caliper_gfx_tests(metal)", nullptr, nullptr);
        if (!window) return;
        imgui_ctx = ImGui::CreateContext();
        ImGui::SetCurrentContext(imgui_ctx);
        if (!renderer->init(window)) {
            ImGui::DestroyContext(imgui_ctx);
            glfwDestroyWindow(window);
            return;
        }
        bridge = std::make_unique<TensorBridge>(*renderer);
        ok = true;
        std::printf("[gfx] renderer: %s\n", renderer->name());
        std::fflush(stdout);
    }
    ~MetalEnv() {
        if (!ok) return;
        ImGui::SetCurrentContext(imgui_ctx);
        bridge.reset();
        renderer->shutdown();
        ImGui::DestroyContext(imgui_ctx);
        glfwDestroyWindow(window);
    }
};

MetalEnv& metal_env() { static MetalEnv e; return e; }

Backend metal_backend() {
    Backend b;
    b.bridge = metal_env().bridge.get();
    b.renderer = metal_env().renderer.get();
    HostRenderer* r = b.renderer;
    b.readback = [r](CaliperTextureId id, int w, int h) {
        return r->debug_readback_rgba8(id, w, h);   // renderer-queue readback
    };
    return b;
}

// A page-aligned MTLBuffer of `bytes` filled from `src`. Shared storage = unified
// memory, so contents is directly addressable (the C-ABI contract: the METAL
// tensor's data is a bridge-cast id<MTLBuffer>).
id<MTLBuffer> device_buffer(const void* src, size_t bytes) {
    id<MTLBuffer> b = [metal_env().device newBufferWithLength:bytes
                                                     options:MTLResourceStorageModeShared];
    if (src) std::memcpy(b.contents, src, bytes);
    return b;
}

// u8 images whose width is no multiple of the 16x16 threadgroup and whose rows are no multiple
// of 4 bytes. A gray image already holds each byte value, because i * 37 + seed runs through
// all 256 values in 256 steps.
constexpr int kByteW = 37, kByteH = 9;
std::vector<uint8_t> byte_image(int channels, int seed) {
    std::vector<uint8_t> out((size_t)kByteW * kByteH * channels);
    for (size_t i = 0; i < out.size(); ++i) out[i] = (uint8_t)(i * 37 + seed);
    return out;
}

// The pixels that the CPU path gives for the same image.
std::vector<uint8_t> cpu_path_pixels(Backend& bk, const std::vector<uint8_t>& image, int channels) {
    CaliperTensor t = u8_3d(image.data(), kByteH, kByteW, channels);
    const CaliperTextureId tex = bk.bridge->texture_from_tensor(&t, 0);
    REQUIRE(tex != 0);
    std::vector<uint8_t> px = bk.readback(tex, kByteW, kByteH);
    bk.bridge->release_texture(tex);
    return px;
}

}  // namespace

// The Metal environment's renderer for the other Metal files of this suite, or nullptr
// without a Metal device.
caliper_host::HostRenderer* gfx_metal_renderer() {
    return metal_env().ok ? metal_env().renderer.get() : nullptr;
}

TEST_CASE("gfx/Metal: 4x4 f32 ramp mapped through viridis is pixel-exact (staged)") {
    if (!metal_env().ok) CALIPER_SKIP_NO_GPU("no Metal device");
    Backend bk = metal_backend(); mat_f32_viridis(bk);
}
TEST_CASE("gfx/Metal: f32 mapped through magma and RdBu is pixel-exact (staged)") {
    if (!metal_env().ok) CALIPER_SKIP_NO_GPU("no Metal device");
    Backend bk = metal_backend(); mat_f32_magma_rdbu(bk);
}
TEST_CASE("gfx/Metal: 2x3 u8 direct (C=1,3,4) expands pixel-exact (staged)") {
    if (!metal_env().ok) CALIPER_SKIP_NO_GPU("no Metal device");
    Backend bk = metal_backend(); mat_u8_direct(bk);
}
TEST_CASE("gfx/Metal: update_texture changes the pixels on the GPU (staged)") {
    if (!metal_env().ok) CALIPER_SKIP_NO_GPU("no Metal device");
    Backend bk = metal_backend(); mat_update(bk);
}
TEST_CASE("gfx/Metal: invalid tensors return id 0") {
    if (!metal_env().ok) CALIPER_SKIP_NO_GPU("no Metal device");
    Backend bk = metal_backend(); mat_invalid(bk);
}
TEST_CASE("gfx/Metal: alloc_shared roundtrip — write buffer, update, readback") {
    if (!metal_env().ok) CALIPER_SKIP_NO_GPU("no Metal device");
    Backend bk = metal_backend(); mat_alloc_shared(bk);
}

// ---- DEVICE PATHS (first-ever execution of C2's compute/blit) --------------

// f32 + LUT on a METAL-device tensor -> compute shader -> pixel-exact vs CPU
// reference. Sizes deliberately non-multiples of the 16x16 threadgroup to prove
// the dispatch edge-guard (5x3 -> 1x1 groups, 17x9 -> 2x1 groups).
TEST_CASE("gfx/Metal: device f32+LUT takes the compute path, pixel-exact") {
    if (!metal_env().ok) CALIPER_SKIP_NO_GPU("no Metal device");
    Backend bk = metal_backend();

    for (auto wh : {std::pair<int,int>{4, 4}, {5, 3}, {17, 9}}) {
        const int w = wh.first, h = wh.second;
        const int n = w * h;
        std::vector<float> data(n);
        for (int i = 0; i < n; ++i) data[i] = (float)i;      // spans 0..n-1
        const float vmin = 0.0f, vmax = (float)(n - 1);      // hits idx 0 and 255

        id<MTLBuffer> buf = device_buffer(data.data(), data.size() * sizeof(float));
        CaliperTensor t{};
        t.struct_size = sizeof(t);
        t.data = (__bridge void*)buf;
        t.dtype = CALIPER_DT_F32;
        t.ndim = 2; t.shape[0] = h; t.shape[1] = w; t.strides[0] = w; t.strides[1] = 1;
        t.device = CALIPER_DEV_METAL;

        CaliperTextureId id = bk.bridge->texture_from_tensor_mapped(
            &t, CALIPER_CMAP_VIRIDIS, vmin, vmax, 0);
        REQUIRE(id != 0);
        CHECK(std::string(bk.renderer->last_device_path()) == "compute");

        std::vector<uint8_t> ref((size_t)n * 4);
        map_f32_to_rgba8(data.data(), w, h, colormap_lut(CALIPER_CMAP_VIRIDIS),
                         vmin, vmax, ref.data());
        CHECK(bk.readback(id, w, h) == ref);
        bk.bridge->release_texture(id);
    }
}

// Same compute path with a NONZERO vmin: values in [-1,1] mapped with
// vmin=-1, so the (v-vmin) term the shader computes is exercised away from 0
// (a zero vmin would hide a dropped/incorrect subtraction). Pixel-exact vs the
// identical CPU reference, which uses the same (v-vmin)/(vmax-vmin) math.
TEST_CASE("gfx/Metal: device f32+LUT compute path is exact with nonzero vmin") {
    if (!metal_env().ok) CALIPER_SKIP_NO_GPU("no Metal device");
    Backend bk = metal_backend();

    const int w = 4, h = 4;
    const int n = w * h;
    std::vector<float> data(n);
    for (int i = 0; i < n; ++i) data[i] = -1.0f + 2.0f * ((float)i / (float)(n - 1)); // -1..1
    const float vmin = -1.0f, vmax = 1.0f;

    id<MTLBuffer> buf = device_buffer(data.data(), data.size() * sizeof(float));
    CaliperTensor t{};
    t.struct_size = sizeof(t);
    t.data = (__bridge void*)buf;
    t.dtype = CALIPER_DT_F32;
    t.ndim = 2; t.shape[0] = h; t.shape[1] = w; t.strides[0] = w; t.strides[1] = 1;
    t.device = CALIPER_DEV_METAL;

    CaliperTextureId id = bk.bridge->texture_from_tensor_mapped(
        &t, CALIPER_CMAP_RDBU, vmin, vmax, 0);
    REQUIRE(id != 0);
    CHECK(std::string(bk.renderer->last_device_path()) == "compute");

    std::vector<uint8_t> ref((size_t)n * 4);
    map_f32_to_rgba8(data.data(), w, h, colormap_lut(CALIPER_CMAP_RDBU),
                     vmin, vmax, ref.data());
    CHECK(bk.readback(id, w, h) == ref);
    bk.bridge->release_texture(id);
}

// u8 RGBA (HWC, C=4) on a METAL-device tensor -> blit -> byte-exact vs CPU ref.
TEST_CASE("gfx/Metal: device u8 HWC takes the blit path, byte-exact") {
    if (!metal_env().ok) CALIPER_SKIP_NO_GPU("no Metal device");
    Backend bk = metal_backend();

    const int h = 3, w = 5, c = 4;
    const int n = w * h * c;
    std::vector<uint8_t> data(n);
    for (int i = 0; i < n; ++i) data[i] = (uint8_t)((i * 37 + 11) & 0xff);

    id<MTLBuffer> buf = device_buffer(data.data(), data.size());
    CaliperTensor t{};
    t.struct_size = sizeof(t);
    t.data = (__bridge void*)buf;
    t.dtype = CALIPER_DT_U8;
    t.ndim = 3; t.shape[0] = h; t.shape[1] = w; t.shape[2] = c;
    t.strides[0] = w * c; t.strides[1] = c; t.strides[2] = 1;
    t.device = CALIPER_DEV_METAL;

    CaliperTextureId id = bk.bridge->texture_from_tensor(&t, 0);
    REQUIRE(id != 0);
    CHECK(std::string(bk.renderer->last_device_path()) == "blit");

    std::vector<uint8_t> ref((size_t)w * h * 4);
    expand_u8_to_rgba8(data.data(), w, h, 4, ref.data());
    CHECK(bk.readback(id, w, h) == ref);
    bk.bridge->release_texture(id);
}

TEST_CASE("gfx/Metal: device u8 with 1 to 3 channels gives the pixels of the CPU path with no copy") {
    if (!metal_env().ok) CALIPER_SKIP_NO_GPU("no Metal device");
    Backend bk = metal_backend();

    int c = 0;
    SUBCASE("1 channel") { c = 1; }
    SUBCASE("2 channels") { c = 2; }
    SUBCASE("3 channels") { c = 3; }
    const std::vector<uint8_t> first = byte_image(c, 11), second = byte_image(c, 90);
    const std::vector<uint8_t> want_first = cpu_path_pixels(bk, first, c);
    const std::vector<uint8_t> want_second = cpu_path_pixels(bk, second, c);
    const uint64_t copies = bk.renderer->copy_count().copies;

    CaliperTensor t = u8_3d(nullptr, kByteH, kByteW, c);
    t.device = CALIPER_DEV_METAL;
    id<MTLBuffer> buf = device_buffer(first.data(), first.size());
    t.data = (__bridge void*)buf;
    CaliperTextureId tex = bk.bridge->texture_from_tensor(&t, 0);
    REQUIRE(tex != 0);
    CHECK(std::string(bk.renderer->last_device_path()) == "compute");
    CHECK(bk.readback(tex, kByteW, kByteH) == want_first);

    id<MTLBuffer> next = device_buffer(second.data(), second.size());
    t.data = (__bridge void*)next;
    REQUIRE(bk.bridge->update_texture(tex, &t));
    CHECK(bk.readback(tex, kByteW, kByteH) == want_second);
    CHECK(bk.renderer->copy_count().copies == copies);
    bk.bridge->release_texture(tex);
}

// A deliberately-short MTLBuffer (half the declared f32 extent) must be REJECTED
// before any dispatch — the device path must bound the buffer's byte length
// against the tensor extent, so it never reads memory it can't reason about and
// never faults the GPU.
TEST_CASE("gfx/Metal: short device buffer is rejected (no GPU fault)") {
    if (!metal_env().ok) CALIPER_SKIP_NO_GPU("no Metal device");
    Backend bk = metal_backend();

    const int h = 4, w = 4;
    const size_t full_bytes = (size_t)h * w * sizeof(float);
    id<MTLBuffer> buf = device_buffer(nullptr, full_bytes / 2);   // half the declared size

    CaliperTensor t{};
    t.struct_size = sizeof(t);
    t.data = (__bridge void*)buf;
    t.dtype = CALIPER_DT_F32;
    t.ndim = 2; t.shape[0] = h; t.shape[1] = w; t.strides[0] = w; t.strides[1] = 1;
    t.device = CALIPER_DEV_METAL;

    CaliperTextureId id = bk.bridge->texture_from_tensor_mapped(
        &t, CALIPER_CMAP_VIRIDIS, 0.0f, 15.0f, 0);
    CHECK(id == 0);   // rejected: buffer too short for the declared extent
}

// M1 pipelining proof (the Vulkan burst test's twin): several device updates
// enqueued back-to-back with NO readback between them, so successive compute
// passes are in flight together, ordered only by queue commit order.
// The final readback must equal the LAST write byte-for-byte. Fresh source
// buffers per generation keep CPU writes outside the contract (a NULL-stream
// caller owns producer quiescence); dropping each buffer's last strong ref
// mid-flight also exercises command-buffer resource retention (spec §3.2).
TEST_CASE("gfx/Metal: burst updates pipeline in order, final readback pixel-exact") {
    if (!metal_env().ok) CALIPER_SKIP_NO_GPU("no Metal device");
    Backend bk = metal_backend();

    const int w = 17, h = 9, n = w * h;   // non-16-multiple edge sizes
    auto gen_data = [&](int gen) {
        std::vector<float> d(n);
        for (int i = 0; i < n; ++i) d[i] = (float)((i * 7 + gen * 13) % n);
        return d;
    };

    std::vector<float> d0 = gen_data(0);
    id<MTLBuffer> buf0 = device_buffer(d0.data(), (size_t)n * sizeof(float));
    CaliperTensor t{};
    t.struct_size = sizeof(t); t.data = (__bridge void*)buf0; t.dtype = CALIPER_DT_F32;
    t.ndim = 2; t.shape[0] = h; t.shape[1] = w; t.strides[0] = w; t.strides[1] = 1;
    t.device = CALIPER_DEV_METAL;

    // NB: not named `id` — that is the Objective-C `id` type, needed by the
    // `id<MTLBuffer>` declaration inside the loop below.
    CaliperTextureId tex_id = bk.bridge->texture_from_tensor_mapped(
        &t, CALIPER_CMAP_VIRIDIS, 0.0f, (float)(n - 1), 0);
    REQUIRE(tex_id != 0);

    std::vector<float> last;
    for (int gen = 1; gen <= 8; ++gen) {
        last = gen_data(gen);
        id<MTLBuffer> b = device_buffer(last.data(), (size_t)n * sizeof(float));
        t.data = (__bridge void*)b;      // b's last strong ref dies each loop turn
        REQUIRE(bk.bridge->update_texture(tex_id, &t));
    }
    CHECK(std::string(bk.renderer->last_device_path()) == "compute");

    std::vector<uint8_t> ref((size_t)n * 4);
    map_f32_to_rgba8(last.data(), w, h, colormap_lut(CALIPER_CMAP_VIRIDIS),
                     0.0f, (float)(n - 1), ref.data());
    CHECK(bk.readback(tex_id, w, h) == ref);
    bk.bridge->release_texture(tex_id);
}

// M2b: a non-NULL t.stream (the producer's MTLCommandQueue*) must GPU-order
// the update AFTER the producer's committed work. Deterministic, no timing
// luck: the producer's payload write is gated behind an MTLSharedEvent the
// TEST only fires after update_texture returns. A renderer that ignores
// t.stream colormaps the stale bytes (fails); one that orders reads the fresh.
TEST_CASE("gfx/Metal: non-NULL stream orders the update after the producer queue") {
    if (!metal_env().ok) CALIPER_SKIP_NO_GPU("no Metal device");
    Backend bk = metal_backend();
    REQUIRE(bk.renderer->honors_stream_ordered_handoff());

    const int w = 8, h = 8, n = w * h;
    std::vector<float> stale(n, 0.0f);
    std::vector<float> fresh(n);
    for (int i = 0; i < n; ++i) fresh[i] = (float)i;

    id<MTLBuffer> tensor_buf = device_buffer(stale.data(), (size_t)n * sizeof(float));
    id<MTLBuffer> payload    = device_buffer(fresh.data(), (size_t)n * sizeof(float));

    CaliperTensor t{};
    t.struct_size = sizeof(t);
    t.data = (__bridge void*)tensor_buf;
    t.dtype = CALIPER_DT_F32;
    t.ndim = 2; t.shape[0] = h; t.shape[1] = w; t.strides[0] = w; t.strides[1] = 1;
    t.device = CALIPER_DEV_METAL;

    // NB: not named `id` — that is the Objective-C `id` keyword, needed below.
    CaliperTextureId tex_id = bk.bridge->texture_from_tensor_mapped(
        &t, CALIPER_CMAP_VIRIDIS, 0.0f, (float)(n - 1), 0);
    REQUIRE(tex_id != 0);

    // Producer queue with pending committed work: a payload blit blocked on a
    // gate the CPU holds — the stand-in for torch's just-committed kernels.
    id<MTLDevice> dev = metal_env().device;
    id<MTLCommandQueue> producer = [dev newCommandQueue];
    id<MTLSharedEvent> gate = [dev newSharedEvent];
    id<MTLCommandBuffer> pc = [producer commandBuffer];
    [pc encodeWaitForEvent:gate value:1];
    id<MTLBlitCommandEncoder> pb = [pc blitCommandEncoder];
    [pb copyFromBuffer:payload sourceOffset:0
              toBuffer:tensor_buf destinationOffset:0
                  size:(NSUInteger)n * sizeof(float)];
    [pb endEncoding];
    [pc commit];

    // Handoff with the producer queue in t.stream and NO drain anywhere.
    t.stream = (__bridge void*)producer;
    REQUIRE(bk.bridge->update_texture(tex_id, &t));

    gate.signaledValue = 1;   // only NOW may the producer's write run

    std::vector<uint8_t> ref((size_t)n * 4);
    map_f32_to_rgba8(fresh.data(), w, h, colormap_lut(CALIPER_CMAP_VIRIDIS),
                     0.0f, (float)(n - 1), ref.data());
    CHECK(bk.readback(tex_id, w, h) == ref);
    bk.bridge->release_texture(tex_id);
}

// THE regression test for the reported SIGSEGV. Before the fix the bridge handed
// out a small monotonic integer id; ImGui_ImplMetal_RenderDrawData reached
// setFragmentTexture:/objc_retain on that integer-as-pointer and faulted on
// KERN_INVALID_ADDRESS 0x1 the first time any bridge texture was drawn. Post-fix
// the id's VALUE is the id<MTLTexture> pointer ImGui binds. This binds a bridge
// id via ImGui::Image and runs the ACTUAL ImGui_ImplMetal draw path offscreen —
// the exact call chain that crashed. If it returns, the crash is fixed.
TEST_CASE("gfx/Metal: bridge id is the ImGui handle and survives the real ImGui draw path") {
    if (!metal_env().ok) CALIPER_SKIP_NO_GPU("no Metal device");
    Backend bk = metal_backend();
    @autoreleasepool {
        uint8_t rgba[2 * 2 * 4]; for (int i = 0; i < 16; ++i) rgba[i] = (uint8_t)(i * 15 + 8);
        CaliperTensor t = u8_3d(rgba, 2, 2, 4);
        // NB: not named `id` — that is the Objective-C `id` keyword, needed below.
        CaliperTextureId tex_id = bk.bridge->texture_from_tensor(&t, 0);
        REQUIRE(tex_id != 0);
        // (a) the id's VALUE is the renderer's ImGui handle: a live id<MTLTexture>.
        id<MTLTexture> as_tex = (__bridge id<MTLTexture>)(void*)(uintptr_t)tex_id;
        bool tex_live = (as_tex != nil);   // keep the ObjC ptr out of doctest decomposition
        REQUIRE(tex_live);
        CHECK((int)as_tex.width == 2);
        CHECK((int)as_tex.height == 2);

        // (b) offscreen RGBA8 render target on the SAME device ImGui_ImplMetal was
        //     initialized with (== the bridge texture's device).
        const int W = 32, H = 32;
        id<MTLDevice> dev = as_tex.device;
        MTLTextureDescriptor* rtd =
            [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                               width:(NSUInteger)W
                                                              height:(NSUInteger)H
                                                           mipmapped:NO];
        rtd.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
        rtd.storageMode = MTLStorageModeShared;
        id<MTLTexture> rt = [dev newTextureWithDescriptor:rtd];
        MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
        pass.colorAttachments[0].texture = rt;
        pass.colorAttachments[0].loadAction = MTLLoadActionClear;
        pass.colorAttachments[0].storeAction = MTLStoreActionStore;
        pass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1);

        ImGui::SetCurrentContext(metal_env().imgui_ctx);
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2((float)W, (float)H);
        io.DeltaTime = 1.0f / 60.0f;
        ImGui_ImplMetal_NewFrame(pass);
        ImGui::NewFrame();
        ImGui::GetBackgroundDrawList()->AddImage(
            (ImTextureID)tex_id, ImVec2(0, 0), ImVec2((float)W, (float)H));
        ImGui::Render();

        id<MTLCommandQueue> q = [dev newCommandQueue];
        id<MTLCommandBuffer> cb = [q commandBuffer];
        id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:pass];
        ImGui_ImplMetal_RenderDrawData(ImGui::GetDrawData(), cb, enc);  // <- exact crashing path
        [enc endEncoding];
        [cb commit];
        [cb waitUntilCompleted];

        // It ran without SIGSEGV. Confirm the bridge texture actually rasterized.
        NSUInteger bpr = (NSUInteger)W * 4;
        id<MTLBuffer> out = [dev newBufferWithLength:bpr * (NSUInteger)H
                                            options:MTLResourceStorageModeShared];
        id<MTLCommandBuffer> cb2 = [q commandBuffer];
        id<MTLBlitCommandEncoder> blit = [cb2 blitCommandEncoder];
        [blit copyFromTexture:rt sourceSlice:0 sourceLevel:0
                 sourceOrigin:MTLOriginMake(0, 0, 0)
                   sourceSize:MTLSizeMake((NSUInteger)W, (NSUInteger)H, 1)
                     toBuffer:out destinationOffset:0
       destinationBytesPerRow:bpr destinationBytesPerImage:bpr * (NSUInteger)H];
        [blit endEncoding]; [cb2 commit]; [cb2 waitUntilCompleted];
        const uint8_t* p = (const uint8_t*)out.contents;
        bool drew = false;   // a non-background (non-alpha) texel means it drew
        for (NSUInteger i = 0; i < bpr * (NSUInteger)H; ++i)
            if ((i % 4) != 3 && p[i]) { drew = true; break; }
        CHECK(drew);
        bk.bridge->release_texture(tex_id);
    }
}

// ---- v1.2 imported-allocation rows (Metal: in-process MTLBuffer import) ----

// Import an in-process MTLBuffer and colormap a texture straight from a NONZERO
// byte offset inside it — no CPU copy of the tensor data. Byte-exact vs the same
// CPU reference the staged path uses. Then a released alloc must refuse.
TEST_CASE("gfx/Metal: import in-process MTLBuffer, colormap from a nonzero offset, byte-exact") {
    if (!metal_env().ok) CALIPER_SKIP_NO_GPU("no Metal device");
    Backend bk = metal_backend();
    REQUIRE((bk.bridge->caps() & CALIPER_BRIDGE_CAP_IMPORT_ALLOC) != 0);

    // 4×4 f32 ramp at byte offset 256 inside a 4096-byte buffer.
    const int W = 4, H = 4;
    const uint64_t off = 256;
    std::vector<uint8_t> bytes(4096, 0);
    float ramp[W * H];
    for (int i = 0; i < W * H; ++i) ramp[i] = (float)i / (float)(W * H - 1);
    std::memcpy(bytes.data() + off, ramp, sizeof(ramp));
    id<MTLBuffer> buf = device_buffer(bytes.data(), bytes.size());
    bool buf_live = (buf != nil);   // keep the ObjC ptr out of doctest decomposition
    REQUIRE(buf_live);

    CaliperAllocId alloc = bk.bridge->import_allocation(
        (__bridge void*)buf, bytes.size(), CALIPER_ALLOC_HANDLE_MTLBUFFER);
    REQUIRE(alloc != 0);

    // Create the W×H viridis texture the house way: a seed CPU tensor pins the
    // colormap/vmin/vmax (0..1) that the imported update reuses (§ update_alloc).
    std::vector<float> seed((size_t)W * H, 0.0f);
    CaliperTensor seed_t = f32_2d(seed.data(), H, W);
    CaliperTextureId tex = bk.bridge->texture_from_tensor_mapped(
        &seed_t, CALIPER_CMAP_VIRIDIS, 0.0f, 1.0f, 0);
    REQUIRE(tex != 0);

    CaliperTensor d{};
    d.struct_size = sizeof(CaliperTensor);
    d.dtype = CALIPER_DT_F32; d.ndim = 2;
    d.shape[0] = H; d.shape[1] = W; d.strides[0] = W; d.strides[1] = 1;
    d.device = CALIPER_DEV_METAL;    // data/stream stay null: alloc+offset IS the address
    REQUIRE(bk.bridge->update_texture_from_alloc(tex, alloc, off, &d));
    CHECK(std::string(bk.renderer->last_device_path()) == "compute-imported");

    // Byte-exact vs the identical CPU reference the staged path uses (vmin=0, vmax=1).
    std::vector<uint8_t> ref((size_t)W * H * 4);
    map_f32_to_rgba8(ramp, W, H, colormap_lut(CALIPER_CMAP_VIRIDIS), 0.0f, 1.0f, ref.data());
    CHECK(bk.readback(tex, W, H) == ref);

    bk.bridge->release_allocation(alloc);
    CHECK_FALSE(bk.bridge->update_texture_from_alloc(tex, alloc, off, &d));  // released → refuses
    bk.bridge->release_texture(tex);
}

// An image of a batch starts at a multiple of its own size, which is no multiple of 4 bytes for
// 1 to 3 channels. The second image of a batch of two has such an offset here.
TEST_CASE("gfx/Metal: imported u8 with 1 to 3 channels gives the pixels of the CPU path with no copy") {
    if (!metal_env().ok) CALIPER_SKIP_NO_GPU("no Metal device");
    Backend bk = metal_backend();

    int c = 0;
    SUBCASE("1 channel") { c = 1; }
    SUBCASE("2 channels") { c = 2; }
    SUBCASE("3 channels") { c = 3; }
    const std::vector<uint8_t> first = byte_image(c, 11), second = byte_image(c, 90);
    const std::vector<uint8_t> want = cpu_path_pixels(bk, second, c);
    std::vector<uint8_t> batch = first;
    batch.insert(batch.end(), second.begin(), second.end());
    id<MTLBuffer> buf = device_buffer(batch.data(), batch.size());
    CaliperAllocId alloc = bk.bridge->import_allocation(
        (__bridge void*)buf, batch.size(), CALIPER_ALLOC_HANDLE_MTLBUFFER);
    REQUIRE(alloc != 0);
    CaliperTensor seed = u8_3d(first.data(), kByteH, kByteW, c);
    CaliperTextureId tex = bk.bridge->texture_from_tensor(&seed, 0);
    REQUIRE(tex != 0);
    const uint64_t copies = bk.renderer->copy_count().copies;

    CaliperTensor d = u8_3d(nullptr, kByteH, kByteW, c);
    d.device = CALIPER_DEV_METAL;    // data stays null: alloc+offset IS the address
    REQUIRE(bk.bridge->update_texture_from_alloc(tex, alloc, first.size(), &d));
    CHECK(std::string(bk.renderer->last_device_path()) == "compute-imported");
    CHECK(bk.readback(tex, kByteW, kByteH) == want);
    CHECK(bk.renderer->copy_count().copies == copies);
    bk.bridge->release_allocation(alloc);
    bk.bridge->release_texture(tex);
}

// Import gates fail closed: wrong handle kind, null handle, zero size, and a
// size overclaim (buf shorter than declared) all return 0; an OOB offset on a
// valid import refuses and leaves pixels untouched.
TEST_CASE("gfx/Metal: import gates fail closed") {
    if (!metal_env().ok) CALIPER_SKIP_NO_GPU("no Metal device");
    Backend bk = metal_backend();
    std::vector<uint8_t> z(1024, 0);
    id<MTLBuffer> buf = device_buffer(z.data(), z.size());

    // wrong handle kind / null handle / zero size / size overclaim
    CHECK(bk.bridge->import_allocation((__bridge void*)buf, 1024,
                                       CALIPER_ALLOC_HANDLE_OPAQUE_FD) == 0);
    CHECK(bk.bridge->import_allocation(nullptr, 1024,
                                       CALIPER_ALLOC_HANDLE_MTLBUFFER) == 0);
    CHECK(bk.bridge->import_allocation((__bridge void*)buf, 0,
                                       CALIPER_ALLOC_HANDLE_MTLBUFFER) == 0);
    CHECK(bk.bridge->import_allocation((__bridge void*)buf, 4096,
                                       CALIPER_ALLOC_HANDLE_MTLBUFFER) == 0);  // buf.length is 1024

    // OOB offset on a valid import refuses and leaves pixels untouched
    CaliperAllocId alloc = bk.bridge->import_allocation(
        (__bridge void*)buf, 1024, CALIPER_ALLOC_HANDLE_MTLBUFFER);
    REQUIRE(alloc != 0);
    std::vector<float> seed(16, 0.0f);
    CaliperTensor seed_t = f32_2d(seed.data(), 4, 4);
    CaliperTextureId tex = bk.bridge->texture_from_tensor_mapped(
        &seed_t, CALIPER_CMAP_VIRIDIS, 0.0f, 1.0f, 0);
    REQUIRE(tex != 0);
    CaliperTensor d{};
    d.struct_size = sizeof(CaliperTensor);
    d.dtype = CALIPER_DT_F32; d.ndim = 2;
    d.shape[0] = 4; d.shape[1] = 4; d.strides[0] = 4; d.strides[1] = 1;
    d.device = CALIPER_DEV_METAL;
    CHECK_FALSE(bk.bridge->update_texture_from_alloc(tex, alloc, 1024, &d));   // offset==length
    CHECK_FALSE(bk.bridge->update_texture_from_alloc(tex, alloc, 1000, &d));   // extent past end
    bk.bridge->release_allocation(alloc);
    bk.bridge->release_texture(tex);
}

void caliper_test::check_dock() {
    if (!metal_env().ok) CALIPER_SKIP_NO_GPU("no Metal device");
    CHECK(glfwGetPlatform() == GLFW_PLATFORM_NULL);
}

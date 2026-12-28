// Tensors of a CUDA stream in textures of the Linux renderer (vulkan_tensors.h).
// Each stream case holds the stream at a gate that only the test opens. A call that
// waited for the stream on the CPU would never return. The copy counters of the
// renderer show that no value crossed host memory.
#include "support/gfx/cuda_block.h"
#include "support/gfx/cuda_tensor.h"
#include "support/gpu_skip.h"
#include "gpu/colormaps/colormap_ref.h"

#include <caliper/services/tensor_bridge_v1_2.h>
#include <cuda_runtime.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <future>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <dirent.h>

using namespace caliper_host;
using caliper_test::Backend;
using caliper_test::blocks_ready;
using caliper_test::CudaBlock;
using caliper_test::CudaTensor;
using caliper_test::kBlockExport;
using caliper_test::on_direct_path;
using caliper_test::vk_backend;
using caliper_test::vk_cuda_ready;
using caliper_test::vk_draw_frame;

namespace {

// Work on this stream starts when the test opens the gate.
struct HeldStream {
    cudaStream_t stream = nullptr;
    std::promise<void> gate;
    std::shared_future<void> opened = gate.get_future().share();
    bool open_ = false;

    HeldStream() {
        REQUIRE(cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking) == cudaSuccess);
        REQUIRE(cudaLaunchHostFunc(stream, [](void* p) { static_cast<HeldStream*>(p)->opened.wait(); }, this) ==
                cudaSuccess);
    }
    HeldStream(const HeldStream&) = delete;
    ~HeldStream() {
        open();
        cudaStreamSynchronize(stream);
        cudaStreamDestroy(stream);
    }
    void open() {
        if (!std::exchange(open_, true)) gate.set_value();
    }
    bool held() const { return cudaStreamQuery(stream) == cudaErrorNotReady; }
    void copy(cudadrv::CUdeviceptr to, const CudaTensor& from) {
        REQUIRE(cudaMemcpyAsync(reinterpret_cast<void*>(to), from.t.data, from.bytes, cudaMemcpyDeviceToDevice,
                                stream) == cudaSuccess);
    }
};

std::vector<float> ramp(int n, int generation) {
    std::vector<float> out(n);
    for (int i = 0; i < n; ++i) out[i] = float((i * 3 + generation * 41) % 251);
    return out;
}

std::vector<uint8_t> mapped(const std::vector<float>& values, int w, int h) {
    std::vector<uint8_t> out(size_t(w) * h * 4);
    map_f32_to_rgba8(values.data(), w, h, colormap_lut(CALIPER_CMAP_VIRIDIS), 0.f, 250.f, out.data());
    return out;
}

CaliperTensor described(const CudaTensor& tensor, void* stream) {
    CaliperTensor t = tensor.t;
    t.stream = stream;
    return t;
}

// CUDA waits for each stream of the context when it frees an image. Thus the images of
// earlier textures must go before a case holds a stream. The second frame waits for the first.
void free_earlier_images(HostRenderer* renderer) {
    REQUIRE(cudaDeviceSynchronize() == cudaSuccess);
    vk_draw_frame(renderer, 0);
    vk_draw_frame(renderer, 0);
}

size_t open_descriptors() {
    size_t count = 0;
    DIR* folder = opendir("/proc/self/fd");
    REQUIRE(folder != nullptr);
    while (readdir(folder)) ++count;
    closedir(folder);
    return count;
}

}  // namespace

TEST_CASE("gfx/Linux tensors: the bridge pairs with CUDA and grants streams and imports") {
    if (!vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    Backend bk = vk_backend();
    CHECK(bk.renderer->interop_device() == CALIPER_DEV_CUDA);
    CHECK(bk.bridge->caps() == (CALIPER_BRIDGE_CAP_STREAM_ORDERED | CALIPER_BRIDGE_CAP_IMPORT_ALLOC));
}

TEST_CASE("gfx/Linux tensors: an update follows its stream, and neither the call nor the frame waits on the CPU") {
    if (!vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    Backend bk = vk_backend();
    const int w = 67, h = 41, n = w * h;
    const auto before = ramp(n, 0), after = ramp(n, 1), last = ramp(n, 2);
    CudaTensor values(before.data(), n * sizeof(float));
    CudaTensor next(after.data(), n * sizeof(float)), final(last.data(), n * sizeof(float));
    CudaTensor second(before.data(), n * sizeof(float));
    values.f32(w, h);
    second.f32(w, h);
    const auto copies = bk.renderer->copy_count();
    const auto id = bk.bridge->texture_from_tensor_mapped(&values.t, CALIPER_CMAP_VIRIDIS, 0.f, 250.f, 0);
    REQUIRE(id != 0);
    CHECK(bk.readback(id, w, h) == mapped(before, w, h));
    free_earlier_images(bk.renderer);
    {
        HeldStream stream, other;
        const auto t = described(values, stream.stream);
        stream.copy(values.buf, next);
        REQUIRE(bk.bridge->update_texture(id, &t));
        CHECK(on_direct_path(bk.renderer));
        vk_draw_frame(bk.renderer, id);
        // The frame reads the held image, thus this update of another stream takes the second image.
        other.copy(second.buf, final);
        const auto u = described(second, other.stream);
        REQUIRE(bk.bridge->update_texture(id, &u));
        CHECK(stream.held());
        CHECK(other.held());
        // The second stream opens first, and its kernel still runs behind the first update.
        other.open();
        CHECK(stream.held());
        CHECK(other.held());
        stream.open();
        CHECK(bk.readback(id, w, h) == mapped(last, w, h));
    }
    vk_draw_frame(bk.renderer, id);
    bk.bridge->release_texture(id);
    CHECK(bk.renderer->copy_count().copies == copies.copies);
    CHECK(bk.renderer->copy_count().bytes == copies.bytes);
}

TEST_CASE("gfx/Linux tensors: a texture can go while its kernel still waits") {
    if (!vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    Backend bk = vk_backend();
    const int w = 256, h = 256, n = w * h;
    const auto values = ramp(n, 0);
    CudaTensor source(values.data(), n * sizeof(float));
    source.f32(w, h);
    free_earlier_images(bk.renderer);
    {
        HeldStream stream;
        const auto t = described(source, stream.stream);
        const auto id = bk.bridge->texture_from_tensor_mapped(&t, CALIPER_CMAP_VIRIDIS, 0.f, 250.f, 0);
        REQUIRE(id != 0);
        bk.bridge->release_texture(id);
        CHECK(stream.held());
        vk_draw_frame(bk.renderer, 0);   // the frame collects what ended, and this kernel did not
        CHECK(stream.held());
        stream.open();
        CHECK(cudaStreamSynchronize(stream.stream) == cudaSuccess);
    }
    vk_draw_frame(bk.renderer, 0);
    const auto id = bk.bridge->texture_from_tensor_mapped(&source.t, CALIPER_CMAP_VIRIDIS, 0.f, 250.f, 0);
    REQUIRE(id != 0);
    CHECK(bk.readback(id, w, h) == mapped(values, w, h));
    bk.bridge->release_texture(id);
}

TEST_CASE("gfx/Linux tensors: bytes with 1 to 4 channels stay on the device") {
    if (!vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    Backend bk = vk_backend();
    const int w = 33, h = 17;
    std::vector<uint8_t> bytes(size_t(w) * h * 4);
    for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = uint8_t(i * 31 + 7);
    const auto copies = bk.renderer->copy_count();
    for (int channels = 1; channels <= 4; ++channels) {
        CAPTURE(channels);
        CudaTensor source(bytes.data(), size_t(w) * h * channels);
        source.u8(w, h, channels);
        std::vector<uint8_t> expected;
        for (int i = 0; i < w * h; ++i) {
            const uint8_t* p = &bytes[size_t(i) * channels];
            expected.push_back(p[0]);
            expected.push_back(channels > 1 ? p[1] : p[0]);
            expected.push_back(channels > 2 ? p[2] : channels > 1 ? 0 : p[0]);
            expected.push_back(channels > 3 ? p[3] : 255);
        }
        const auto id = bk.bridge->texture_from_tensor(&source.t, 0);
        REQUIRE(id != 0);
        CHECK(std::string(bk.renderer->last_device_path()) == "direct-blit");
        CHECK(bk.readback(id, w, h) == expected);
        bk.bridge->release_texture(id);
    }
    CHECK(bk.renderer->copy_count().copies == copies.copies);

    // The same counter rises for a tensor in host memory.
    CaliperTensor host{};
    host.struct_size = sizeof(host);
    host.data = bytes.data();
    host.dtype = CALIPER_DT_U8;
    host.ndim = 3;
    host.shape[0] = h; host.shape[1] = w; host.shape[2] = 4;
    host.strides[0] = w * 4; host.strides[1] = 4; host.strides[2] = 1;
    const auto id = bk.bridge->texture_from_tensor(&host, 0);
    REQUIRE(id != 0);
    CHECK(bk.renderer->copy_count().copies == copies.copies + 1);
    bk.bridge->release_texture(id);
}

TEST_CASE("gfx/Linux tensors: an imported allocation follows its stream at each offset of 4 bytes") {
    if (!blocks_ready()) return;
    Backend bk = vk_backend();
    const int w = 19, h = 11, n = w * h;
    const auto before = ramp(n, 0), after = ramp(n, 1);
    CudaBlock block(size_t(n) * sizeof(float) + 64);
    REQUIRE(block.ok);
    CudaTensor next(after.data(), n * sizeof(float));
    CudaTensor first(before.data(), n * sizeof(float));
    first.f32(w, h);
    const auto copies = bk.renderer->copy_count();
    const auto id = bk.bridge->texture_from_tensor_mapped(&first.t, CALIPER_CMAP_VIRIDIS, 0.f, 250.f, 0);
    REQUIRE(id != 0);
    const auto allocation = bk.bridge->import_allocation(block.os_handle, block.size, kBlockExport.bridge_type);
    REQUIRE(allocation != 0);
    free_earlier_images(bk.renderer);
    for (uint64_t offset : {0, 4, 36}) {
        CAPTURE(offset);
        // Another image is in front, thus the import must bring the texture of the layer back.
        REQUIRE(bk.bridge->update_texture(id, &first.t));
        CHECK(bk.readback(id, w, h) == mapped(before, w, h));
        REQUIRE(cudadrv::api()->cuMemcpyDtoD(block.va + offset, first.buf, first.bytes) == cudadrv::CUDA_SUCCESS);
        HeldStream stream;
        stream.copy(block.va + offset, next);
        auto t = described(first, stream.stream);
        t.data = nullptr;
        REQUIRE(bk.bridge->update_texture_from_alloc(id, allocation, offset, &t));
        CHECK(std::string(bk.renderer->last_device_path()) == "compute-imported");
        vk_draw_frame(bk.renderer, id);
        CHECK(stream.held());
        stream.open();
        CHECK(bk.readback(id, w, h) == mapped(after, w, h));
    }
    bk.bridge->release_allocation(allocation);
    bk.bridge->release_texture(id);
    CHECK(bk.renderer->copy_count().copies == copies.copies);
}

TEST_CASE("gfx/Linux tensors: a refused import keeps no descriptor, and an accepted one keeps its own") {
    if (!blocks_ready()) return;
    Backend bk = vk_backend();
    CudaBlock block(4096);
    REQUIRE(block.ok);
    const auto import = [&](void* handle, uint64_t bytes, uint32_t type) {
        return bk.bridge->import_allocation(handle, bytes, type);
    };
    const auto warm = import(block.os_handle, block.size, kBlockExport.bridge_type);
    REQUIRE(warm != 0);
    bk.bridge->release_allocation(warm);
    const size_t open = open_descriptors();
    CHECK(import(block.os_handle, block.size, CALIPER_ALLOC_HANDLE_OPAQUE_WIN32) == 0);
    CHECK(import(reinterpret_cast<void*>(intptr_t(-1)), block.size, kBlockExport.bridge_type) == 0);
    CHECK(open_descriptors() == open);
    const auto allocation = import(block.os_handle, block.size, kBlockExport.bridge_type);
    REQUIRE(allocation != 0);
    bk.bridge->release_allocation(allocation);
    // The instrument still owns the handle that it gave.
    const auto again = import(block.os_handle, block.size, kBlockExport.bridge_type);
    CHECK(again != 0);
    bk.bridge->release_allocation(again);
    CHECK(open_descriptors() == open);
}

TEST_CASE("gfx/Linux tensors: a graph capture of the model stays whole while textures come and go") {
    if (!vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    Backend bk = vk_backend();
    const std::vector<float> large(64 * 48, 1.f), small(40 * 30, 2.f);
    CudaTensor first(large.data(), large.size() * sizeof(float)), second(small.data(), small.size() * sizeof(float));
    CudaTensor captured(small.data(), small.size() * sizeof(float));
    first.f32(64, 48);
    second.f32(40, 30);
    vk_draw_frame(bk.renderer, 0);

    // The mode global is the default of torch.cuda.graph. It refuses unsafe calls of each other thread.
    std::promise<cudaError_t> begun;
    std::promise<void> drawn;
    cudaError_t result = cudaErrorUnknown;
    size_t nodes = 0;
    std::thread model([&] {
        cudaStream_t stream = nullptr;
        cudaGraph_t graph = nullptr;
        // PyTorch makes each stream with this flag. The default stream of an update has no order with it.
        auto started = cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking);
        if (!started) started = cudaStreamBeginCapture(stream, cudaStreamCaptureModeGlobal);
        if (!started) started = cudaMemsetAsync(reinterpret_cast<void*>(captured.buf), 0, captured.bytes, stream);
        begun.set_value(started);
        drawn.get_future().wait();
        result = cudaStreamEndCapture(stream, &graph);
        if (graph) {
            cudaGraphGetNodes(graph, nullptr, &nodes);
            cudaGraphDestroy(graph);
        }
        cudaStreamDestroy(stream);
    });
    CHECK(begun.get_future().get() == cudaSuccess);

    const int64_t shape[] = {48, 64};
    CaliperTensor shared{};
    CaliperTextureId memory = 0;
    const auto released = bk.bridge->texture_from_tensor_mapped(&first.t, CALIPER_CMAP_VIRIDIS, 0.f, 250.f, 0);
    const bool allocated = bk.bridge->alloc_shared(CALIPER_DT_F32, 2, shape, &shared, &memory);
    vk_draw_frame(bk.renderer, released);
    bk.bridge->release_texture(released);
    if (allocated) bk.bridge->free_shared(memory);
    // The next frames and a texture of another size free the objects of the released textures.
    vk_draw_frame(bk.renderer, 0);
    vk_draw_frame(bk.renderer, 0);
    const auto next = bk.bridge->texture_from_tensor_mapped(&second.t, CALIPER_CMAP_VIRIDIS, 0.f, 250.f, 0);
    vk_draw_frame(bk.renderer, next);

    drawn.set_value();
    model.join();
    CHECK(released != 0);
    CHECK(allocated);
    CHECK(shared.device == CALIPER_DEV_CUDA);
    CHECK(next != 0);
    CHECK(result == cudaSuccess);
    CHECK(nodes == 1);
    bk.bridge->release_texture(next);
}

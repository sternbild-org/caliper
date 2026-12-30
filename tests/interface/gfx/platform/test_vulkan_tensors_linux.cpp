// Tensors of a CUDA stream in textures of the Linux renderer (vulkan_tensors.h).
// Each stream case holds the stream at a gate that only the test opens. A call that
// waited for the stream on the CPU would never return. The copy counters of the
// renderer show that no value crossed host memory.
#include "support/gfx/cuda_block.h"
#include "support/gfx/cuda_tensor.h"
#include "support/gpu_skip.h"
#include "gpu/colormaps/colormap_ref.h"
#include "runtime/renderer/linux_vulkan.h"

#include <caliper/services/tensor_bridge_v1_2.h>
#include <cuda_runtime.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <future>
#include <map>
#include <memory>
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
using caliper_test::new_vk_backend;
using caliper_test::on_direct_path;
using caliper_test::vk_backend;
using caliper_test::vk_cuda_ready;
using caliper_test::vk_draw_frame;

namespace {

struct Stream {
    cudaStream_t stream = nullptr;
    Stream() { REQUIRE(cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking) == cudaSuccess); }
    Stream(const Stream&) = delete;
    ~Stream() {
        cudaStreamSynchronize(stream);
        cudaStreamDestroy(stream);
    }
    void copy(cudadrv::CUdeviceptr to, const CudaTensor& from) {
        REQUIRE(cudaMemcpyAsync(reinterpret_cast<void*>(to), from.t.data, from.bytes, cudaMemcpyDeviceToDevice,
                                stream) == cudaSuccess);
    }
};

// Work on this stream starts when the test opens the gate. CUDA runs the host functions of all
// streams in one thread, thus a second held stream also starts behind the first one.
struct HeldStream : Stream {
    std::promise<void> gate;
    std::shared_future<void> opened = gate.get_future().share();
    bool open_ = false;

    HeldStream() {
        REQUIRE(cudaLaunchHostFunc(stream, [](void* p) { static_cast<HeldStream*>(p)->opened.wait(); }, this) ==
                cudaSuccess);
    }
    ~HeldStream() {
        open();
        cudaStreamSynchronize(stream);
    }
    void open() {
        if (!std::exchange(open_, true)) gate.set_value();
    }
    bool held() const { return cudaStreamQuery(stream) == cudaErrorNotReady; }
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

// A map on the device with the pixels that a texture of it shows.
struct MapSource {
    int w, h;
    std::vector<float> values;
    std::vector<uint8_t> pixels;
    CudaTensor tensor;
    MapSource(int width, int height, int generation)
        : w(width), h(height), values(ramp(w * h, generation)), pixels(mapped(values, w, h)),
          tensor(values.data(), values.size() * sizeof(float)) {
        tensor.f32(w, h);
    }
    CaliperTextureId texture(const Backend& bk, void* stream = nullptr) const {
        const auto t = described(tensor, stream);
        const auto id = bk.bridge->texture_from_tensor_mapped(&t, CALIPER_CMAP_VIRIDIS, 0.f, 250.f, 0);
        REQUIRE(id != 0);
        CHECK(on_direct_path(bk.renderer));
        return id;
    }
};

// A renderer with no window, beside the renderer of the test window and on its device.
struct Canvas {
    ImGuiContext* window = ImGui::GetCurrentContext();
    ImGuiContext* context = ImGui::CreateContext();
    std::unique_ptr<HostRenderer> renderer = make_vulkan_renderer();
    std::unique_ptr<TensorBridge> bridge;
    Backend backend;

    Canvas() {
        ImGui::SetCurrentContext(context);
        REQUIRE(renderer->canvas_init(nullptr, HostRenderer::CANVAS_OFFSCREEN, 64, 64));
        bridge = std::make_unique<TensorBridge>(*renderer);
        backend.bridge = bridge.get();
        backend.renderer = renderer.get();
        backend.readback = [this](CaliperTextureId id, int w, int h) { return renderer->debug_readback_rgba8(id, w, h); };
    }
    Canvas(const Canvas&) = delete;
    ~Canvas() {
        bridge.reset();
        renderer->canvas_shutdown();
        ImGui::DestroyContext(context);
        ImGui::SetCurrentContext(window);
    }
    void draw(CaliperTextureId id) {
        ImGui::GetIO().DisplaySize = ImVec2(64, 64);
        renderer->canvas_new_frame();
        ImGui::GetBackgroundDrawList()->AddImage(ImTextureID(id), ImVec2(0, 0), ImVec2(64, 64));
        renderer->canvas_render();
    }
};

// The memory that this renderer shares with CUDA. While `full` is set, Vulkan refuses each new allocation of
// it, and the release of one ends that.
struct SharedMemory {
    inline static SharedMemory* now = nullptr;
    std::shared_ptr<caliper_gfx::VulkanDevice> device;
    PFN_vkAllocateMemory allocate;
    PFN_vkFreeMemory release;
    std::map<VkDeviceMemory, VkDeviceSize> held;
    VkDeviceSize last = 0;
    int made = 0, refused = 0;
    bool full = false;

    explicit SharedMemory(HostRenderer* renderer) : device(dynamic_cast<LinuxVulkanRenderer&>(*renderer).device()) {
        now = this;
        allocate = std::exchange(device->vk.vkAllocateMemory, on_allocate);
        release = std::exchange(device->vk.vkFreeMemory, on_free);
    }
    SharedMemory(const SharedMemory&) = delete;
    ~SharedMemory() {
        device->vk.vkAllocateMemory = allocate;
        device->vk.vkFreeMemory = release;
        now = nullptr;
    }
    VkDeviceSize bytes() const {
        VkDeviceSize sum = 0;
        for (const auto& entry : held) sum += entry.second;
        return sum;
    }

    static VKAPI_ATTR VkResult VKAPI_CALL on_allocate(VkDevice d, const VkMemoryAllocateInfo* info,
                                                      const VkAllocationCallbacks* callbacks, VkDeviceMemory* out) {
        bool shared = false;
        for (auto* next = static_cast<const VkBaseInStructure*>(info->pNext); next; next = next->pNext)
            shared |= next->sType == VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO;
        if (shared && now->full) {
            ++now->refused;
            return VK_ERROR_OUT_OF_DEVICE_MEMORY;
        }
        const auto result = now->allocate(d, info, callbacks, out);
        if (shared && result == VK_SUCCESS) {
            ++now->made;
            now->held[*out] = now->last = info->allocationSize;
        }
        return result;
    }
    static VKAPI_ATTR void VKAPI_CALL on_free(VkDevice d, VkDeviceMemory memory, const VkAllocationCallbacks* callbacks) {
        if (now->held.erase(memory)) now->full = false;
        now->release(d, memory, callbacks);
    }
};

// What the last frame sampled for its last image.
uint64_t drawn_descriptor() {
    uint64_t id = 0;
    for (const auto* list : ImGui::GetDrawData()->CmdLists)
        for (const auto& command : list->CmdBuffer)
            if (!command.TexRef._TexData && command.ElemCount) id = uint64_t(command.TexRef._TexID);
    REQUIRE(id != 0);
    return id;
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
    Backend bk = new_vk_backend();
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

TEST_CASE("gfx/Linux tensors: the first texture of a renderer never waits for a stream that holds work") {
    if (!vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    Backend bk = new_vk_backend();
    MapSource first(64, 48, 0), second(40, 30, 1);
    HeldStream model;
    Stream instrument;
    const auto id = first.texture(bk, instrument.stream);
    vk_draw_frame(bk.renderer, id);
    CHECK(bk.readback(id, first.w, first.h) == first.pixels);
    CHECK(model.held());
    {
        // A panel capture starts a second renderer in a frame of the first one.
        Canvas canvas;
        const auto other = second.texture(canvas.backend, instrument.stream);
        canvas.draw(other);
        CHECK(canvas.backend.readback(other, second.w, second.h) == second.pixels);
        CHECK(model.held());
        // The release of its objects waits for each stream.
        model.open();
        canvas.backend.bridge->release_texture(other);
    }
    bk.bridge->release_texture(id);
}

TEST_CASE("gfx/Linux tensors: a texture can go while its kernel still waits") {
    if (!vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    Backend bk = new_vk_backend();
    const int w = 256, h = 256;
    MapSource source(w, h, 0);
    {
        HeldStream stream;
        bk.bridge->release_texture(source.texture(bk, stream.stream));
        CHECK(stream.held());
        vk_draw_frame(bk.renderer, 0);
        CHECK(stream.held());
        stream.open();
        CHECK(cudaStreamSynchronize(stream.stream) == cudaSuccess);
    }
    vk_draw_frame(bk.renderer, 0);
    const auto id = source.texture(bk);
    CHECK(bk.readback(id, w, h) == source.pixels);
    bk.bridge->release_texture(id);
}

TEST_CASE("gfx/Linux tensors: the release of a repeated size never waits for a stream that holds work") {
    if (!vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    Backend bk = new_vk_backend();
    SharedMemory memory(bk.renderer);
    const int w = 64, h = 48;
    MapSource first(w, h, 0), second(w, h, 1), third(w, h, 2);
    const auto kept = first.texture(bk), released = second.texture(bk);
    // A frame drew the texture, and its last update ended.
    vk_draw_frame(bk.renderer, released);
    CHECK(bk.readback(released, w, h) == second.pixels);
    const int made = memory.made;
    {
        HeldStream model;
        Stream instrument;
        bk.bridge->release_texture(released);
        vk_draw_frame(bk.renderer, kept);
        CHECK(model.held());
        // An instrument that makes a texture for each result goes on too.
        const auto next = third.texture(bk, instrument.stream);
        vk_draw_frame(bk.renderer, next);
        CHECK(bk.readback(next, w, h) == third.pixels);
        bk.bridge->release_texture(next);
        vk_draw_frame(bk.renderer, kept);
        const auto last = second.texture(bk, instrument.stream);
        CHECK(bk.readback(last, w, h) == second.pixels);
        bk.bridge->release_texture(last);
        vk_draw_frame(bk.renderer, kept);
        CHECK(model.held());
    }
    CHECK(memory.made == made);
    CHECK(bk.readback(kept, w, h) == first.pixels);
    bk.bridge->release_texture(kept);
}

TEST_CASE("gfx/Linux tensors: the release of shared memory of a repeated size never waits for a stream that holds work") {
    if (!vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    Backend bk = new_vk_backend();
    SharedMemory memory(bk.renderer);
    const int64_t shape[] = {48, 64, 4};
    MapSource source(64, 48, 0);
    CaliperTensor tensor{};
    CaliperTextureId id = 0;
    REQUIRE(bk.bridge->alloc_shared(CALIPER_DT_F32, 2, shape, &tensor, &id));
    REQUIRE(tensor.device == CALIPER_DEV_CUDA);
    REQUIRE(bk.bridge->update_texture(id, &tensor));
    vk_draw_frame(bk.renderer, id);
    const int made = memory.made;
    {
        HeldStream model;
        Stream instrument;
        bk.bridge->free_shared(id);
        vk_draw_frame(bk.renderer, 0);
        // The bytes of an image with four channels need as much memory as the map did.
        REQUIRE(bk.bridge->alloc_shared(CALIPER_DT_U8, 3, shape, &tensor, &id));
        instrument.copy(cudadrv::CUdeviceptr(reinterpret_cast<uintptr_t>(tensor.data)), source.tensor);
        tensor.stream = instrument.stream;
        REQUIRE(bk.bridge->update_texture(id, &tensor));
        vk_draw_frame(bk.renderer, id);
        const auto* bytes = reinterpret_cast<const uint8_t*>(source.values.data());
        CHECK(bk.readback(id, 64, 48) == std::vector<uint8_t>(bytes, bytes + source.tensor.bytes));
        CHECK(model.held());
    }
    CHECK(memory.made == made);
    bk.bridge->free_shared(id);
}

TEST_CASE("gfx/Linux tensors: a frame still draws a texture that the instrument releases in this frame") {
    if (!vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    Backend bk = new_vk_backend();
    const int w = 32, h = 64;
    MapSource before(w, h, 0), after(w, h, 1);
    const auto old = before.texture(bk);
    vk_draw_frame(bk.renderer, old);
    REQUIRE(bk.renderer->window_capture_request());
    bk.renderer->new_frame();
    auto* list = ImGui::GetBackgroundDrawList();
    list->AddImage(ImTextureID(old), ImVec2(0, 0), ImVec2(w, h));
    bk.bridge->release_texture(old);
    const auto next = after.texture(bk);
    list->AddImage(ImTextureID(next), ImVec2(w, 0), ImVec2(2 * w, h));
    bk.renderer->render(2 * w, h);
    vk_draw_frame(bk.renderer, 0);   // starts after the captured frame ended
    std::vector<uint8_t> window;
    int width = 0, height = 0;
    REQUIRE(bk.renderer->window_capture_poll(&window, &width, &height) == HostRenderer::WindowCapture::Ready);
    REQUIRE(width == 2 * w);
    REQUIRE(height == h);
    std::vector<uint8_t> expected;
    for (int y = 0; y < h; ++y)
        for (const auto* half : {&before.pixels, &after.pixels})
            expected.insert(expected.end(), half->begin() + y * w * 4, half->begin() + (y + 1) * w * 4);
    CHECK(window == expected);
    bk.bridge->release_texture(next);
}

TEST_CASE("gfx/Linux tensors: no draw list keeps a descriptor that the next texture takes") {
    if (!vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    Backend bk = new_vk_backend();
    SharedMemory memory(bk.renderer);
    const int w = 64, h = 48;
    MapSource first(w, h, 0), second(w, h, 1), third(w, h, 2), other(33, 17, 3);
    const auto released = first.texture(bk), slow = other.texture(bk);
    vk_draw_frame(bk.renderer, released);
    const auto old = drawn_descriptor();
    bk.bridge->release_texture(released);
    CaliperTextureId next = 0;
    {
        // The frame waits on the GPU for the held stream, and its list draws the old descriptor. The new image
        // gets its layout behind this frame, thus the held stream must end before the other one does.
        Stream instrument;
        HeldStream stream;
        const auto t = described(other.tensor, stream.stream);
        REQUIRE(bk.bridge->update_texture(slow, &t));
        bk.renderer->new_frame();
        ImGui::GetBackgroundDrawList()->AddImage(ImTextureID(slow), ImVec2(0, 0), ImVec2(32, 32));
        ImGui::GetBackgroundDrawList()->AddImage(ImTextureID(old), ImVec2(32, 0), ImVec2(64, 32));
        bk.renderer->render(64, 64);
        // The image is in use, thus this texture gets another one.
        const int made = memory.made;
        next = second.texture(bk, instrument.stream);
        CHECK(memory.made == made + 1);
        CHECK(stream.held());
    }
    CHECK(bk.readback(old, w, h) == first.pixels);
    CHECK(bk.readback(next, w, h) == second.pixels);
    vk_draw_frame(bk.renderer, 0);   // starts after the frame that drew the old descriptor

    const int made = memory.made;
    const auto last = third.texture(bk);
    CHECK(memory.made == made);      // the image serves this texture
    vk_draw_frame(bk.renderer, last);
    CHECK(drawn_descriptor() != old);
    CHECK(bk.readback(last, w, h) == third.pixels);
    CHECK(bk.readback(old, w, h).empty());
    for (const auto id : {slow, next, last}) bk.bridge->release_texture(id);
}

TEST_CASE("gfx/Linux tensors: a failed allocation frees the unused images, and the second try succeeds") {
    if (!vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    Backend bk = new_vk_backend();
    SharedMemory memory(bk.renderer);
    MapSource first(64, 48, 0), second(40, 30, 1);
    const auto released = first.texture(bk);
    vk_draw_frame(bk.renderer, released);
    bk.bridge->release_texture(released);
    vk_draw_frame(bk.renderer, 0);
    memory.full = true;
    const auto id = second.texture(bk);
    CHECK(memory.refused == 1);
    CHECK(memory.held.size() == 1);
    CHECK(bk.readback(id, second.w, second.h) == second.pixels);
    // Nothing is unused now, thus there is no second try.
    memory.full = true;
    CHECK(bk.bridge->texture_from_tensor_mapped(&first.tensor.t, CALIPER_CMAP_VIRIDIS, 0.f, 250.f, 0) == 0);
    CHECK(memory.refused == 2);
    CHECK(bk.readback(id, second.w, second.h) == second.pixels);
    bk.bridge->release_texture(id);
}

TEST_CASE("gfx/Linux tensors: textures of new sizes keep no more memory than the textures needed at one time") {
    if (!vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    Backend bk = new_vk_backend();
    SharedMemory memory(bk.renderer);
    VkDeviceSize most = 0;
    int generation = 0;
    for (const auto& [w, h] : {std::pair{64, 48}, {48, 64}, {200, 120}, {120, 200}, {31, 90}, {64, 48}, {300, 200}}) {
        CAPTURE(w);
        CAPTURE(h);
        MapSource source(w, h, generation++);
        const auto id = source.texture(bk);
        most = std::max(most, memory.last);
        CHECK(memory.bytes() <= most);
        vk_draw_frame(bk.renderer, id);
        CHECK(bk.readback(id, w, h) == source.pixels);
        bk.bridge->release_texture(id);
        vk_draw_frame(bk.renderer, 0);
    }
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
    Backend bk = new_vk_backend();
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

TEST_CASE("gfx/Linux tensors: a new font page and new glyphs never wait for a stream that holds work") {
    if (!blocks_ready()) return;
    Backend bk = new_vk_backend();
    const MapSource first(24, 20, 0);
    CudaBlock block(first.tensor.bytes);
    REQUIRE(block.ok);
    const auto id = first.texture(bk);
    const auto allocation = bk.bridge->import_allocation(block.os_handle, block.size, kBlockExport.bridge_type);
    REQUIRE(allocation != 0);
    // The first frame of the renderer makes the page, and the next one adds glyphs to it.
    int generation = 0;
    for (const char* text : {"old", "gym"}) {
        CAPTURE(text);
        const MapSource next(first.w, first.h, ++generation);
        HeldStream model;
        model.copy(block.va, next.tensor);
        auto t = described(next.tensor, model.stream);
        t.data = nullptr;
        REQUIRE(bk.bridge->update_texture_from_alloc(id, allocation, 0, &t));
        bk.renderer->new_frame();
        ImGui::GetBackgroundDrawList()->AddImage(ImTextureID(id), ImVec2(0, 0), ImVec2(32, 32));
        ImGui::GetBackgroundDrawList()->AddText(ImVec2(0, 40), IM_COL32_WHITE, text);
        const auto* page = ImGui::GetIO().Fonts->TexData;
        CHECK(page->Status == (generation == 1 ? ImTextureStatus_WantCreate : ImTextureStatus_WantUpdates));
        bk.renderer->render(64, 64);
        CHECK(page->Status == ImTextureStatus_OK);
        CHECK(model.held());
        model.open();
        CHECK(bk.readback(id, next.w, next.h) == next.pixels);
    }
    bk.bridge->release_allocation(allocation);
    bk.bridge->release_texture(id);
}

TEST_CASE("gfx/Linux canvas: glyphs that a later frame adds to a font page draw as in a new page") {
    if (!caliper_test::vulkan_available()) CALIPER_SKIP_NO_GPU("no Vulkan ICD");
    const auto capture = [](const Backend& bk, const char* text) {
        REQUIRE(bk.renderer->window_capture_request());
        bk.renderer->new_frame();
        ImGui::GetBackgroundDrawList()->AddText(ImVec2(2, 2), IM_COL32_WHITE, text);
        bk.renderer->render(64, 64);
        std::vector<uint8_t> pixels;
        int w = 0, h = 0;
        auto got = HostRenderer::WindowCapture::Pending;
        while (got == HostRenderer::WindowCapture::Pending) got = bk.renderer->window_capture_poll(&pixels, &w, &h);
        REQUIRE(got == HostRenderer::WindowCapture::Ready);
        return pixels;
    };
    const auto new_page = capture(new_vk_backend(), "gym");
    const Backend bk = new_vk_backend();
    const auto other = capture(bk, "old");
    CHECK(capture(bk, "gym") == new_page);
    CHECK(other != new_page);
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
    Backend bk = new_vk_backend();  // it has no unused objects of an earlier case
    SharedMemory memory(bk.renderer);
    const MapSource source(40, 30, 0), larger(200, 120, 1);
    const CudaTensor captured(source.values.data(), source.values.size() * sizeof(float));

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

    const int64_t shape[] = {30, 40};
    CaliperTensor shared{};
    CaliperTextureId pages = 0;
    const auto first = bk.bridge->texture_from_tensor_mapped(&source.tensor.t, CALIPER_CMAP_VIRIDIS, 0.f, 250.f, 0);
    const bool direct = on_direct_path(bk.renderer);
    const bool allocated = bk.bridge->alloc_shared(CALIPER_DT_F32, 2, shape, &shared, &pages);
    vk_draw_frame(bk.renderer, first);
    const auto pixels = bk.readback(first, 40, 30);
    bk.bridge->release_texture(first);
    if (allocated) bk.bridge->free_shared(pages);
    vk_draw_frame(bk.renderer, 0);
    // The larger texture pushes both unused objects out.
    const auto next = bk.bridge->texture_from_tensor_mapped(&larger.tensor.t, CALIPER_CMAP_VIRIDIS, 0.f, 250.f, 0);
    const auto held = memory.bytes();
    vk_draw_frame(bk.renderer, next);

    drawn.set_value();
    model.join();
    CHECK(first != 0);
    CHECK(direct);
    CHECK(pixels == source.pixels);
    CHECK(allocated);
    CHECK(shared.device == CALIPER_DEV_CUDA);
    CHECK(next != 0);
    CHECK(held == memory.last);
    CHECK(result == cudaSuccess);
    CHECK(nodes == 1);
    bk.bridge->release_texture(next);
}

// CUDA side of a graphics pair: events, buffers and images that graphics exports.
// The graphics thread releases each import after the last use on the device. A
// failed import leaves the caller with no resource.
#include "compute/device/cuda/cuda_interop.h"

#include "compute/device/device_adapter.h"

#include <cmap_direct_ptx.h>
#include <expand_u8_ptx.h>

#include <cstring>
#include <mutex>
#include <unordered_map>

namespace caliper::device {
namespace {
namespace cu = caliper_host::cudadrv;

struct Primary {
    cu::CUdevice ordinal{};
    cu::CUcontext context = nullptr;
    bool current() const { return !cu::api()->cuCtxSetCurrent(context); }
    ~Primary() {
        if (context) cu::api()->cuDevicePrimaryCtxRelease(ordinal);
    }
};

// While a model captures a graph in the mode global, an unsafe call of another thread fails and ends the
// capture. An import or a release here takes no part in that graph, thus it runs in the mode relaxed.
class RelaxedCapture final {
public:
    RelaxedCapture() { exchange(); }
    RelaxedCapture(const RelaxedCapture&) = delete;
    ~RelaxedCapture() { exchange(); }

private:
    void exchange() {
        if (const auto* api = cu::direct_api()) api->cuThreadExchangeStreamCaptureMode(&mode_);
    }
    unsigned int mode_ = cu::kCaptureModeRelaxed;
};

struct Event final : SharedEvent {
    std::shared_ptr<Primary> device;
    cu::CUexternalSemaphore semaphore{};
    ~Event() override {
        RelaxedCapture relaxed;
        if (semaphore && device->current()) cu::api()->cuDestroyExternalSemaphore(semaphore);
    }
    bool signal(uint64_t value, void* stream) override {
        cu::ExternalSemaphoreSignalParams params{};
        params.params.fence.value = value;
        return !cu::api()->cuSignalExternalSemaphoresAsync(&semaphore, &params, 1, stream);
    }
    bool wait(uint64_t value, void* stream) override {
        cu::ExternalSemaphoreWaitParams params{};
        params.params.fence.value = value;
        return !cu::direct_api()->cuWaitExternalSemaphoresAsync(&semaphore, &params, 1, stream);
    }
};

struct Buffer final : SharedBuffer {
    std::shared_ptr<Primary> device;
    cu::CUexternalMemory memory{};
    cu::CUdeviceptr pointer{};
    ~Buffer() override {
        RelaxedCapture relaxed;
        if (!device->current()) return;
        if (pointer) cu::api()->cuMemFree(pointer);
        if (memory) cu::api()->cuDestroyExternalMemory(memory);
    }
    void* data() const override { return reinterpret_cast<void*>(uintptr_t(pointer)); }
    bool write(const void* source, size_t bytes, void* queue) override {
        if (!device->current()) return false;
        const auto src = reinterpret_cast<uintptr_t>(source);
        if (queue) return !cu::api()->cuMemcpyDtoDAsync(pointer, src, bytes, queue);
        return (pointer == src || !cu::api()->cuMemcpyDtoD(pointer, src, bytes)) &&
               !cu::api()->cuCtxSynchronize();
    }
};

class ImageKernels final {
public:
    std::shared_ptr<Primary> device;
    ~ImageKernels() {
        RelaxedCapture relaxed;
        if (!device->current()) return;
        if (direct_) cu::direct_api()->cuModuleUnload(direct_);
        if (bytes_) cu::direct_api()->cuModuleUnload(bytes_);
    }

    bool load() {
        RelaxedCapture relaxed;
        const auto* api = cu::direct_api();
        return api && !api->cuModuleLoadData(&direct_, kCmapDirectPtx) &&
               !api->cuModuleGetFunction(&map_, direct_, "caliper_cmap_f32") &&
               !api->cuModuleGetFunction(&blit_, direct_, "caliper_blit_rgba8") &&
               !api->cuModuleLoadData(&bytes_, kExpandU8Ptx) &&
               !api->cuModuleGetFunction(&expand_, bytes_, "caliper_expand_u8");
    }

    bool write_image(const CaliperTensor& t, cu::CUsurfObject surface, const uint32_t* lut,
                     float vmin, float vmax, std::string& error) {
        int w = int(t.shape[1]), h = int(t.shape[0]);
        // The kernels take byte strides. The lookup maps one f32 per pixel.
        const auto item = lut ? sizeof(float) : sizeof(uint8_t);
        long long sx = t.strides[1] * item, sy = t.strides[0] * item;
        const void* src = t.data;
        int channels = lut ? 0 : int(t.shape[2]);
        long long sc = lut ? 0 : t.strides[2];
        void* map[] = {&src, &surface, &w, &h, &sx, &sy, &vmin, &vmax, const_cast<uint32_t*>(lut)};
        void* expand[] = {&src, &surface, &w, &h, &sx, &sy, &sc, &channels};
        // The blit reads four adjacent bytes. The expansion takes each other byte layout.
        const bool packed = !lut && channels == 4 && sc == 1;
        const auto kernel = lut ? map_ : packed ? blit_ : expand_;
        // A square tile of 256 threads covers eight CUDA warps. Edge threads
        // test the image extent in each kernel before a load or surface write.
        constexpr unsigned tile = 16;
        if (!surface || cu::direct_api()->cuLaunchKernel(kernel,
                (w + tile - 1) / tile, (h + tile - 1) / tile, 1, tile, tile, 1, 0,
                t.stream, lut || packed ? map : expand, nullptr)) {
            error = "The device image kernel failed.";
            return false;
        }
        return true;
    }

private:
    cu::CUmodule direct_ = nullptr, bytes_ = nullptr;
    cu::CUfunction map_ = nullptr, blit_ = nullptr, expand_ = nullptr;
};

// The kernels of a device, or null. CUDA waits for each stream of the context when it loads a module. Thus the
// kernels load with the first pair of the process, before a frame, and each later pair takes the same ones.
std::shared_ptr<ImageKernels> image_kernels(const std::shared_ptr<Primary>& device) {
    static std::mutex mutex;
    static std::unordered_map<cu::CUdevice, std::weak_ptr<ImageKernels>> loaded;
    std::lock_guard<std::mutex> lock(mutex);
    auto& known = loaded[device->ordinal];
    if (auto kernels = known.lock()) return kernels;
    auto kernels = std::make_shared<ImageKernels>();
    kernels->device = device;
    if (!device->current() || !kernels->load()) return {};
    known = kernels;
    return kernels;
}

struct Image final : SharedImage {
    std::shared_ptr<ImageKernels> kernels;
    cu::CUexternalMemory memory = nullptr;
    cu::CUmipmappedArray mip = nullptr;
    cu::CUsurfObject surface = 0;
    bool write(const CaliperTensor& tensor, const uint32_t* lut, float lo, float hi, std::string& error) override {
        return kernels->device->current() && kernels->write_image(tensor, surface, lut, lo, hi, error);
    }
    ~Image() override {
        RelaxedCapture relaxed;
        if (!kernels->device->current()) return;
        if (surface) cu::direct_api()->cuSurfObjectDestroy(surface);
        if (mip) cu::direct_api()->cuMipmappedArrayDestroy(mip);
        if (memory) cu::api()->cuDestroyExternalMemory(memory);
    }
};

class Pair final : public Interop {
public:
    std::shared_ptr<Primary> device = std::make_shared<Primary>();
    std::shared_ptr<ImageKernels> kernels;  // null: the pair takes no image
    CaliperDeviceKind kind() const override { return CALIPER_DEV_CUDA; }
    bool current() override { return device->current(); }
    bool supports_events() const override { return cu::api()->cuImportExternalSemaphore != nullptr; }
    bool supports_images() const override { return kernels != nullptr; }

    std::shared_ptr<SharedEvent> import_event(void* handle) override {
        RelaxedCapture relaxed;
        auto event = std::make_shared<Event>();
        event->device = device;
        if (!current() || !import_timeline(handle, &event->semaphore)) return {};
        return event;
    }

    std::shared_ptr<SharedBuffer> import_buffer(void* handle, uint64_t size) override {
        RelaxedCapture relaxed;
        cu::ExternalMemoryHandleDesc d{};
        d.size = size;
        auto buffer = std::make_shared<Buffer>();
        buffer->device = device;
        if (!current() || !import_memory(handle, d, &buffer->memory)) return {};
        cu::ExternalMemoryBufferDesc b{};
        b.size = size;
        if (cu::api()->cuExternalMemoryGetMappedBuffer(&buffer->pointer, buffer->memory, &b)) return {};
        return buffer;
    }

    std::shared_ptr<SharedImage> import_image(void* handle, uint64_t size, int w, int h) override {
        RelaxedCapture relaxed;
        if (!current() || !kernels) return {};
        auto image = std::make_shared<Image>();
        image->kernels = kernels;
        cu::ExternalMemoryHandleDesc d{};
        d.size = size;
        d.flags = cu::kExtMemDedicated;
        // Vulkan exports a dedicated RGBA8 image with a single base level.
        cu::ExternalMemoryMipmappedArrayDesc md{};
        md.arrayDesc.Width = w;
        md.arrayDesc.Height = h;
        md.arrayDesc.Format = cu::kArrayFormatUnsignedInt8;
        md.arrayDesc.NumChannels = 4;
        md.arrayDesc.Flags = cu::kArray3dSurfaceLdst;
        md.numLevels = 1;
        cu::CUarray level{};
        cu::ResourceDesc rd{};
        rd.resType = cu::kResourceTypeArray;
        auto* api = cu::direct_api();
        if (!import_memory(handle, d, &image->memory) ||
            api->cuExternalMemoryGetMappedMipmappedArray(&image->mip, image->memory, &md) ||
            api->cuMipmappedArrayGetLevel(&level, image->mip, 0)) return {};
        rd.res.array.hArray = level;
        if (api->cuSurfObjectCreate(&image->surface, &rd)) return {};
        return image;
    }
};
}  // namespace

std::unique_ptr<Interop> pair_device(const uint8_t* uuid) {
    auto* api = cu::api();
    int count = 0;
    if (!api || api->cuDeviceGetCount(&count)) return {};
    for (int index = 0; index < count; ++index) {
        cu::CUuuid id{};
        // Ordinals can differ between graphics and compute drivers.
        if (api->cuDeviceGetUuid(&id, index) || std::memcmp(id.bytes, uuid, sizeof(id.bytes))) continue;
        auto result = std::make_unique<Pair>();
        result->device->ordinal = index;
        if (api->cuDevicePrimaryCtxRetain(&result->device->context, index)) return {};
        result->kernels = image_kernels(result->device);
        return result;
    }
    return {};
}
}  // namespace caliper::device

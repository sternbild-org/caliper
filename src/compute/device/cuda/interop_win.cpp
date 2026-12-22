// Win32 external memory and timeline imports. The graphics thread releases
// each mapping before its exported handle and retains the context until then.
// An absent driver or a failed import leaves the caller with no resource.
#include "compute/device/device_adapter.h"
#include "compute/device/cuda/cuda_driver.h"
#include <cmap_direct_ptx.h>
#include <cstring>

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

struct Event final : SharedEvent {
    std::shared_ptr<Primary> device;
    cu::CUexternalSemaphore semaphore{};
    ~Event() override {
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
        if (module_ && device->current()) cu::direct_api()->cuModuleUnload(module_);
    }

    bool load() {
        const auto* api = cu::direct_api();
        return api && !api->cuModuleLoadData(&module_, kCmapDirectPtx) &&
               !api->cuModuleGetFunction(&map_, module_, "caliper_cmap_f32") &&
               !api->cuModuleGetFunction(&blit_, module_, "caliper_blit_rgba8");
    }

    bool write_image(const CaliperTensor& t, cu::CUsurfObject surface, const uint32_t* lut,
                     float vmin, float vmax, std::string& error) {
        int w = int(t.shape[1]), h = int(t.shape[0]);
        // The two kernels take byte strides. The lookup maps one f32 per pixel.
        const auto item = lut ? sizeof(float) : sizeof(uint8_t);
        long long sx = t.strides[1] * item, sy = t.strides[0] * item;
        const void* src = t.data;
        void* args[] = {&src, &surface, &w, &h, &sx, &sy, &vmin, &vmax, const_cast<uint32_t*>(lut)};
        // A square tile of 256 threads covers eight CUDA warps. Edge threads
        // test the image extent in both kernels before a load or surface write.
        constexpr unsigned tile = 16;
        if (!surface || cu::direct_api()->cuLaunchKernel(lut ? map_ : blit_,
                (w + tile - 1) / tile, (h + tile - 1) / tile, 1, tile, tile, 1, 0,
                t.stream, args, nullptr)) {
            error = "The device image kernel failed.";
            return false;
        }
        return true;
    }

private:
    cu::CUmodule module_ = nullptr;
    cu::CUfunction map_ = nullptr, blit_ = nullptr;
};

struct Image final : SharedImage {
    std::shared_ptr<ImageKernels> kernels;
    bool write(const CaliperTensor& tensor, const uint32_t* lut, float lo, float hi, std::string& error) override {
        return kernels->device->current() && kernels->write_image(tensor, surface, lut, lo, hi, error);
    }
    cu::CUexternalMemory memory = nullptr;
    cu::CUmipmappedArray mip = nullptr;
    cu::CUsurfObject surface = 0;
    ~Image() override {
        if (!kernels->device->current()) return;
        if (surface) cu::direct_api()->cuSurfObjectDestroy(surface);
        if (mip) cu::direct_api()->cuMipmappedArrayDestroy(mip);
        if (memory) cu::api()->cuDestroyExternalMemory(memory);
    }
};

class Pair final : public Interop {
public:
    std::shared_ptr<Primary> device = std::make_shared<Primary>();
    std::shared_ptr<ImageKernels> kernels;
    CaliperDeviceKind kind() const override { return CALIPER_DEV_CUDA; }
    bool current() override { return device->current(); }
    bool supports_events() const override { return cu::api()->cuImportExternalSemaphore != nullptr; }
    bool supports_images() const override { return cu::direct_api() != nullptr; }

    std::shared_ptr<SharedEvent> import_event(void* handle) override {
        cu::ExternalSemaphoreHandleDesc d{};
        d.type = cu::kExtSemHandleTypeTimelineOpaqueWin32;
        d.handle.win32.handle = handle;
        auto event = std::make_shared<Event>();
        event->device = device;
        if (!current() || cu::api()->cuImportExternalSemaphore(&event->semaphore, &d)) return {};
        return event;
    }

    std::shared_ptr<SharedBuffer> import_buffer(void* handle, uint64_t size) override {
        cu::ExternalMemoryHandleDesc d{};
        d.type = cu::kExtMemHandleTypeOpaqueWin32;
        d.handle.win32.handle = handle;
        d.size = size;
        auto buffer = std::make_shared<Buffer>();
        buffer->device = device;
        if (!current() || cu::api()->cuImportExternalMemory(&buffer->memory, &d)) return {};
        cu::ExternalMemoryBufferDesc b{};
        b.size = size;
        if (cu::api()->cuExternalMemoryGetMappedBuffer(&buffer->pointer, buffer->memory, &b)) return {};
        return buffer;
    }

    std::shared_ptr<SharedImage> import_image(void* handle, uint64_t size, int w, int h) override {
        if (!current()) return {};
        if (!kernels) {
            auto loaded = std::make_shared<ImageKernels>();
            loaded->device = device;
            if (!loaded->load()) return {};
            kernels = std::move(loaded);
        }
        auto owner = std::make_shared<Image>();
        owner->kernels = kernels;
        cu::ExternalMemoryHandleDesc d{};
        d.type = cu::kExtMemHandleTypeOpaqueWin32;
        d.handle.win32.handle = handle;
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
        if (!current() || !api || cu::api()->cuImportExternalMemory(&owner->memory, &d) ||
            api->cuExternalMemoryGetMappedMipmappedArray(&owner->mip, owner->memory, &md) ||
            api->cuMipmappedArrayGetLevel(&level, owner->mip, 0)) return {};
        rd.res.array.hArray = level;
        if (api->cuSurfObjectCreate(&owner->surface, &rd)) return {};
        return owner;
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
        return result;
    }
    return {};
}
}  // namespace caliper::device

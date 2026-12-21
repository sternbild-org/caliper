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

class ImageKernels final : public Kernels {
public:
    ~ImageKernels() override {
        if (module_) cu::direct_api()->cuModuleUnload(module_);
    }

    bool load() {
        const auto* api = cu::direct_api();
        return api && !api->cuModuleLoadData(&module_, kCmapDirectPtx) &&
               !api->cuModuleGetFunction(&map_, module_, "caliper_cmap_f32") &&
               !api->cuModuleGetFunction(&blit_, module_, "caliper_blit_rgba8");
    }

    bool write_image(const CaliperTensor& t, const ExternalMemory& image, const uint32_t* lut,
                     float vmin, float vmax, std::string& error) override {
        auto surface = image.surface;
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

struct Image {
    cu::CUexternalMemory memory = nullptr;
    cu::CUmipmappedArray mip = nullptr;
    cu::CUsurfObject surface = 0;
    ~Image() {
        if (surface) cu::direct_api()->cuSurfObjectDestroy(surface);
        if (mip) cu::direct_api()->cuMipmappedArrayDestroy(mip);
        if (memory) cu::api()->cuDestroyExternalMemory(memory);
    }
};

class Pair final : public Interop {
public:
    cu::CUdevice ordinal{};
    cu::CUcontext context = nullptr;
    ~Pair() override {
        if (context) cu::api()->cuDevicePrimaryCtxRelease(ordinal);
    }

    CaliperDeviceKind kind() const override { return CALIPER_DEV_CUDA; }
    bool current() override { return !cu::api()->cuCtxSetCurrent(context); }
    bool timelines() const override { return cu::api()->cuImportExternalSemaphore != nullptr; }
    bool images() const override { return cu::direct_api() != nullptr; }
    std::unique_ptr<Kernels> kernels() override {
        auto result = std::make_unique<ImageKernels>();
        if (!current() || !result->load()) return {};
        return result;
    }

    std::shared_ptr<void> timeline(void* handle) override {
        cu::ExternalSemaphoreHandleDesc d{};
        d.type = cu::kExtSemHandleTypeTimelineOpaqueWin32;
        d.handle.win32.handle = handle;
        cu::CUexternalSemaphore semaphore{};
        if (!current() || cu::api()->cuImportExternalSemaphore(&semaphore, &d)) return {};
        return {semaphore, cu::api()->cuDestroyExternalSemaphore};
    }

    bool signal(void* semaphore, uint64_t value, void* stream) override {
        cu::ExternalSemaphoreSignalParams params{};
        params.params.fence.value = value;
        return !cu::api()->cuSignalExternalSemaphoresAsync(&semaphore, &params, 1, stream);
    }

    bool wait(void* semaphore, uint64_t value, void* stream) override {
        cu::ExternalSemaphoreWaitParams params{};
        params.params.fence.value = value;
        return !cu::direct_api()->cuWaitExternalSemaphoresAsync(&semaphore, &params, 1, stream);
    }

    bool copy(uint64_t dst, uint64_t src, size_t bytes, void* stream) override {
        return !cu::api()->cuMemcpyDtoDAsync(dst, src, bytes, stream);
    }

    bool copy_and_wait(uint64_t dst, uint64_t src, size_t bytes) override {
        return (dst == src || !cu::api()->cuMemcpyDtoD(dst, src, bytes)) &&
               !cu::api()->cuCtxSynchronize();
    }

    std::shared_ptr<void> buffer(void* handle, uint64_t size, uint64_t& address) override {
        cu::ExternalMemoryHandleDesc d{};
        d.type = cu::kExtMemHandleTypeOpaqueWin32;
        d.handle.win32.handle = handle;
        d.size = size;
        cu::CUexternalMemory memory{};
        if (!current() || cu::api()->cuImportExternalMemory(&memory, &d)) return {};
        std::shared_ptr<void> owner(memory, cu::api()->cuDestroyExternalMemory);
        cu::ExternalMemoryBufferDesc b{};
        b.size = size;
        cu::CUdeviceptr ptr{};
        if (cu::api()->cuExternalMemoryGetMappedBuffer(&ptr, memory, &b)) return {};
        address = ptr;
        return owner;
    }

    ExternalMemory image(void* handle, uint64_t size, int w, int h) override {
        auto owner = std::make_shared<Image>();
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
        ExternalMemory image;
        image.kind = ExternalKind::Win32Memory;
        image.handle = handle;
        image.size = size;
        image.surface = owner->surface;
        image.owner = std::move(owner);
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
        result->ordinal = index;
        if (api->cuDevicePrimaryCtxRetain(&result->context, index)) return {};
        return result;
    }
    return {};
}
}  // namespace caliper::device

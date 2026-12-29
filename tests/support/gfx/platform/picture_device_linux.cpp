// One CUDA device, with the Vulkan device of the same identity and registered memory for the tensors.
#include "support/gfx/picture_device.h"

#include "compute/device/device_adapter.h"
#include "compute/device/storage.h"
#include "compute/gfx/vulkan_graphics.h"
#include "compute/gfx/vulkan_surface.h"
#include "compute/producer/producer_linux.h"
#include "gpu/shaders/generated/programs_vulkan.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

namespace picture_test {
namespace {

// No window samples an offscreen target.
struct OffscreenSink final : caliper_gfx::VulkanTextureSink {
    uint64_t sample(VkImageView, VkImageLayout, std::shared_ptr<void>) override { return 0; }
    void release(uint64_t) override {}
};

}  // namespace

struct Device::Native {
    std::shared_ptr<caliper::device::Storage> storage;
    std::shared_ptr<caliper::device::Kernels> kernels;
    std::shared_ptr<caliper_gfx::VulkanDevice> device;
    OffscreenSink sink;

    ~Native() {
        device.reset();
        std::string error;
        if (!storage || (storage->collect(&error) && storage->close(&error))) return;
        // A tool without a test framework uses the device too.
        std::fprintf(stderr, "[pictures] the storage did not close: %s\n", error.c_str());
        std::abort();
    }
};

const bool Device::import_checks_size = true;

Device::Device() : native_(std::make_unique<Native>()), programs(caliper_gfx::shaders::kVulkanPrograms) {
    auto* adapter = caliper::device::find(CALIPER_DEV_CUDA);
    if (!adapter) {
        why = "no CUDA adapter";
        return;
    }
    native_->storage = adapter->open_storage(0, why);
    if (native_->storage) native_->kernels = adapter->open_kernels(0, {}, why);
    if (!native_->kernels) return;
    // The validation layer also checks each draw of the suites.
    caliper_gfx::VulkanSurface offscreen;
    native_->device = caliper_gfx::make_vulkan_device(native_->storage->uuid(), &why, true, &offscreen);
    if (native_->device) backend = caliper_gfx::make_vulkan_graphics(native_->device, native_->sink, &why);
    if (backend) std::printf("[pictures] vulkan: %s\n", backend->caps().adapter);
}

Device::~Device() = default;

// The colormap test uses the backend even when the build has no CUDA producer.
// The producer target supplies these entry points only with both dependencies.
#if defined(CALIPER_PRODUCER_HAVE_SANDBOX) && defined(CALIPER_PRODUCER_HAVE_WGSL)
caliper_producer_status Device::create(caliper_producer** out, caliper_producer_error* error) {
    return caliper_producer_linux::create(native_->storage, native_->kernels, out, error);
}

caliper_producer_status Device::import(caliper_producer* runtime, caliper_producer_tensor tensor,
                                       const std::vector<std::uint8_t>& bytes, std::uint32_t* handle,
                                       caliper_producer_error* error) {
    std::string reason;
    auto memory = native_->storage->allocate(std::max<std::size_t>((bytes.size() + 15) / 16 * 16, 16), 16, &reason);
    if (!memory) throw std::runtime_error("no registered memory for a tensor: " + reason);
    if (!bytes.empty()) std::memcpy(memory->info().host_base, bytes.data(), bytes.size());
    caliper::device::TensorView view;
    view.data = memory->info().device_base;
    view.byte_size = bytes.size();
    view.device_ordinal = native_->storage->device_ordinal();
    view.dtype = tensor.dtype;
    view.shape.assign(tensor.shape, tensor.shape + tensor.ndim);
    return caliper_producer_linux::import_tensor(runtime, tensor.name, view, memory, handle, error);
}

caliper_producer_status Device::read(caliper_producer* runtime, std::uint32_t program, const char* name,
                                     caliper_producer_output* out, std::vector<std::uint8_t>* bytes,
                                     caliper_producer_error* error) {
    caliper_producer_linux::Resource resource;
    const auto status = caliper_producer_linux::read_resource(runtime, program, name, &resource, error);
    *out = resource.metadata;
    *bytes = std::move(resource.bytes);
    return status;
}

#endif

}  // namespace picture_test

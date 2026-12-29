// The default Metal device that also runs Torch, with shared buffers for the tensors.
#include "support/gfx/picture_device.h"

#import <Metal/Metal.h>
#import <MetalPerformanceShaders/MetalPerformanceShaders.h>

#include "compute/gfx/metal_backend.h"
#include "compute/producer/caliper_producer_derive.h"
#include "gpu/shaders/generated/programs_metal.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace picture_test {

struct Device::Native {
    id<MTLDevice> device = nil;
    id<MTLCommandQueue> queue = nil;
};

const bool Device::import_checks_size = false;

Device::Device() : native_(std::make_unique<Native>()), programs(caliper_gfx::shaders::kMetalPrograms) {
    native_->device = MTLCreateSystemDefaultDevice();
    if (native_->device == nil) {
        why = "no Metal device";
        return;
    }
    if (!MPSSupportsMTLDevice(native_->device)) {
        why = "no Metal device that MPS supports";
        return;
    }
    native_->queue = [native_->device newCommandQueue];
    backend = caliper_gfx::make_metal_backend((__bridge void*)native_->device, (__bridge void*)native_->queue);
    if (backend) std::printf("[pictures] metal: %s\n", backend->caps().adapter);
    else why = "the graphics layer made no Metal backend";
}

Device::~Device() = default;

caliper_producer_status Device::create(caliper_producer** out, caliper_producer_error* error) {
    return caliper_producer_create((__bridge void*)native_->device, out, error);
}

caliper_producer_status Device::import(caliper_producer* runtime, caliper_producer_tensor tensor,
                                       const std::vector<std::uint8_t>& bytes, std::uint32_t* handle,
                                       caliper_producer_error* error) {
    // A shared buffer has at least one block of 16 bytes. The runtime retains it.
    id<MTLBuffer> buffer = [native_->device newBufferWithLength:std::max<std::size_t>((bytes.size() + 15) / 16 * 16, 16)
                                                        options:MTLResourceStorageModeShared];
    if (!bytes.empty()) std::memcpy([buffer contents], bytes.data(), bytes.size());
    tensor.buffer = (__bridge void*)buffer;
    tensor.byte_offset = 0;
    tensor.byte_size = bytes.size();
    return caliper_producer_import(runtime, &tensor, handle, error);
}

caliper_producer_status Device::read(caliper_producer* runtime, std::uint32_t program, const char* name,
                                     caliper_producer_output* out, std::vector<std::uint8_t>* bytes,
                                     caliper_producer_error* error) {
    const auto status = caliper_producer_read_resource(runtime, program, name, out, error);
    bytes->clear();
    if (status == CALIPER_PRODUCER_OK && out->byte_size) {
        const auto* base = static_cast<const std::uint8_t*>(caliper_gfx::metal_buffer_contents(out->buffer)) + out->byte_offset;
        bytes->assign(base, base + out->byte_size);
    }
    return status;
}

}  // namespace picture_test

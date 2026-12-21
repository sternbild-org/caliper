// Shared Metal storage. ARC retains each buffer and its mapping across threads.
// Callers serialize writes and publish only complete slots. Refusals return no segment.
#import <Metal/Metal.h>
#include "compute/device/device_adapter.h"
#include <caliper/services/tensor_bridge_v1_2.h>
#include <unistd.h>

namespace caliper::device {
namespace {

std::shared_ptr<void> retain(id object) {
    if (!object) return {};
    return {(__bridge_retained void*)object, [](void* p) { (void)(__bridge_transfer id)p; }};
}

id<MTLDevice> resolve(void* device) {
    if (!device) return MTLCreateSystemDefaultDevice();
    id object = (__bridge id)device;
    return [object conformsToProtocol:@protocol(MTLDevice)] ? object : nil;
}

id<MTLBuffer> buffer_object(void* data) {
    id object = (__bridge id)data;
    return [object conformsToProtocol:@protocol(MTLBuffer)] ? object : nil;
}

std::unique_ptr<Segment> describe(id<MTLBuffer> buffer, uint64_t offset, uint64_t bytes,
                                  bool read_only, std::string& error) {
    // Check subtraction before forming a pointer. Private buffers have no CPU view.
    if (!buffer || !bytes || offset > buffer.length || bytes > buffer.length - offset) {
        error = !buffer ? "null MTLBuffer" : "the MTLBuffer is shorter than the size claimed. The view exceeds the MTLBuffer length " +
            std::to_string(buffer.length) + ".";
        return {};
    }
    auto result = std::make_unique<Segment>();
    auto& memory = result->memory;
    memory.kind = ExternalKind::NativeBuffer;
    memory.handle_type = (__bridge const void*)@protocol(MTLBuffer);
    memory.owner = retain(buffer);
    result->data = memory.handle = memory.owner.get();
    memory.size = buffer.length;
    memory.read_only = read_only;
    result->bytes = bytes;
    result->offset = offset;
    if (buffer.storageMode != MTLStorageModePrivate && buffer.contents) {
        memory.mapped = buffer.contents;
        result->host_pointer = static_cast<unsigned char*>(buffer.contents) + offset;
    }
    return result;
}

class Metal final : public DeviceAdapter {
public:
    CaliperDeviceKind kind() const override { return CALIPER_DEV_METAL; }

    NativeDevice native_device(void* device, void* buffer) const override {
        @autoreleasepool {
            auto dev = buffer ? buffer_object(buffer).device : resolve(device);
            if (!dev) return {};
            return {retain(dev), dev.registryID, dev.name.UTF8String};
        }
    }

    std::vector<Info> probe() const override {
        @autoreleasepool {
            auto dev = MTLCreateSystemDefaultDevice();
            if (!dev) return {};
            // device.v1 exposes the system device at index zero. Metal reports a
            // recommended working set instead of a separate free heap on unified memory.
            return {{0, dev.name.UTF8String, dev.recommendedMaxWorkingSetSize,
                     dev.recommendedMaxWorkingSetSize, bool(dev.hasUnifiedMemory), dev.maxBufferLength}};
        }
    }

    uint32_t allocation_handle(const void* type) const override {
        // The public import service accepts only a buffer of this protocol.
        return type == (__bridge const void*)@protocol(MTLBuffer) ? CALIPER_ALLOC_HANDLE_MTLBUFFER : 0;
    }

    Capabilities capabilities(int index) const override {
        if (index != 0) return {};
        // A published shared buffer is already coherent. The renderer orders its own queue.
        return {true, true, false, "MTLBuffer", "METAL"};
    }

    std::unique_ptr<Segment> allocate(uint64_t bytes, void* device, std::string& error) override {
        @autoreleasepool {
            auto dev = resolve(device);
            if (!bytes || bytes > dev.maxBufferLength) {
                error = "The requested size is outside the Metal buffer range.";
                return {};
            }
            return describe([dev newBufferWithLength:bytes options:MTLResourceStorageModeShared],
                            0, bytes, false, error);
        }
    }

private:
    std::unique_ptr<Segment> import_memory(const ExternalMemory& memory, int index,
                                          std::string& error, void* device) {
        @autoreleasepool {
            auto dev = resolve(device);
            // newBufferWithBytesNoCopy requires page-aligned pages and a page multiple.
            const auto page = getpagesize();
            if (index != 0 || memory.kind != ExternalKind::HostMemory || !memory.owner ||
                !memory.handle || uintptr_t(memory.handle) % page || !memory.size ||
                memory.size % page || memory.size > dev.maxBufferLength) {
                error = "The shared mapping cannot back a Metal buffer.";
                return {};
            }
            auto owner = memory.owner;
            auto buffer = [dev newBufferWithBytesNoCopy:memory.handle length:memory.size
                              options:MTLResourceStorageModeShared
                              deallocator:^(void*, NSUInteger) { (void)owner.get(); }];
            return describe(buffer, 0, memory.size, memory.read_only, error);
        }
    }

public:
    std::unique_ptr<Segment> create_segment(const SegmentSpec& spec, std::string& error) override {
        return mapped(spec, true, error);
    }
    std::unique_ptr<Segment> open_segment(const SegmentSpec& spec, std::string& error) override {
        return mapped(spec, false, error);
    }
    std::unique_ptr<Segment> wrap_tensor(const TensorMemory& tensor, std::string& error) override {
        if (tensor.index != 0 || tensor.dlpack != dlpack_type(kind())) {
            error = "Invalid Metal tensor device.";
            return {};
        }
        // The caller can be a C++ thread with no autorelease pool. Only the
        // view may extend the lifetime of a borrowed buffer and its mapping.
        @autoreleasepool {
            return describe(buffer_object(tensor.data), tensor.byte_offset, tensor.bytes, true, error);
        }
    }
    std::unique_ptr<Read> read(const Segment& s, const ReadSpec& spec, std::string& error) override {
        return host().read(s, spec, error);
    }
    bool copy_to_host(const Segment& s, void* dst, std::string& error) override {
        return host().copy_to_host(s, dst, error);
    }

private:
    static DeviceAdapter& host() { return *find(CALIPER_DEV_CPU); }
    std::unique_ptr<Segment> mapped(SegmentSpec spec, bool create, std::string& error) {
        // Pad only the backing store. Readers see the requested byte span.
        const auto bytes = spec.bytes;
        const uint64_t page = getpagesize();
        if (!bytes || bytes > SIZE_MAX - (page - 1)) {
            error = "Invalid shared buffer size.";
            return {};
        }
        spec.bytes = ((bytes + page - 1) / page) * page;
        auto pages = create ? host().create_segment(spec, error) : host().open_segment(spec, error);
        if (!pages) return {};
        auto result = import_memory(pages->memory, spec.index, error, spec.device);
        if (result) result->bytes = bytes;
        return result;
    }
};

}  // namespace

DeviceAdapter& register_metal() {
    static Metal adapter;
    return adapter;
}
}  // namespace caliper::device

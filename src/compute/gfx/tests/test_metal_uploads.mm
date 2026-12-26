// Each case owns its Metal resources on the test thread. The device refuses one
// staging allocation while the queue records any attempt to submit that write.
#import <Metal/Metal.h>

#include "compute/gfx/metal_backend.h"
#include "support/gpu_skip.h"

#include <array>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

@interface CaliperUploadDevice : NSObject
@property(nonatomic, strong) id<MTLDevice> device;
@property(nonatomic) BOOL refuseNext;
@end

@implementation CaliperUploadDevice
- (id)forwardingTargetForSelector:(SEL)selector { return _device; }
- (id<MTLBuffer>)newBufferWithLength:(NSUInteger)length options:(MTLResourceOptions)options {
    if (!_refuseNext) return [_device newBufferWithLength:length options:options];
    _refuseNext = NO;
    return nil;
}
- (id<MTLBuffer>)newBufferWithBytes:(const void*)bytes length:(NSUInteger)length options:(MTLResourceOptions)options {
    if (!_refuseNext) return [_device newBufferWithBytes:bytes length:length options:options];
    _refuseNext = NO;
    return nil;
}
@end

@interface CaliperUploadQueue : NSObject
@property(nonatomic, strong) id<MTLCommandQueue> queue;
@property(nonatomic) BOOL watch;
@property(nonatomic) NSUInteger attempts;
@end

@implementation CaliperUploadQueue
- (id<MTLCommandBuffer>)commandBufferWithUnretainedReferences {
    if (_watch) return [self commandBuffer];
    return [_queue commandBufferWithUnretainedReferences];
}
- (id<MTLCommandBuffer>)commandBuffer {
    if (!_watch) return [_queue commandBuffer];
    // Count the request before an invalid source can reach the driver.
    ++_attempts;
    return nil;
}
@end

namespace {
using namespace caliper_gfx;

// One RGBA8 texel also fills one word of a buffer write.
constexpr std::array<uint8_t, 4> original{1, 2, 3, 4}, replacement{5, 6, 7, 8};

struct Upload {
    CaliperUploadDevice* device = [CaliperUploadDevice new];
    CaliperUploadQueue* queue = [CaliperUploadQueue new];
    std::unique_ptr<Backend> backend;
    Texture texture;

    Upload() {
        device.device = caliper_test::force_no_gpu() ? nil : MTLCreateSystemDefaultDevice();
        if (!device.device) return;
        queue.queue = [device.device newCommandQueue];
        REQUIRE((queue.queue != nil));
        backend = make_metal_backend((__bridge void*)device, (__bridge void*)queue);
        // Metal keeps render targets in private storage even on a unified device.
        texture = backend->create_texture({1, 1, Format::RGBA8Unorm, kRenderTarget | kCopyDstTex | kCopySrcTex});
        REQUIRE(texture);
    }

    void refuse_next_upload() {
        backend->take_stats();
        device.refuseNext = YES;
        queue.watch = YES;
    }

    void check_refusal(bool accepted) {
        queue.watch = NO;
        CHECK_FALSE(device.refuseNext);
        CHECK_FALSE(accepted);
        CHECK(backend->last_error().find("staging") != std::string::npos);
        CHECK(queue.attempts == 0);
        const auto stats = backend->take_stats();
        CHECK(stats.copies == 0);
        CHECK(stats.bytes_copied_from_host == 0);
        CHECK(stats.bytes_copied_on_gpu == 0);
    }

    void check_texture() {
        const auto read = backend->read_texture(texture, 0, 0, 1, 1);
        REQUIRE(read);
        REQUIRE(backend->wait(backend->last_use(read)));
        std::vector<uint8_t> bytes;
        REQUIRE(backend->take_readback(read, &bytes));
        CHECK(bytes == std::vector<uint8_t>(original.begin(), original.end()));
    }
};

TEST_CASE("Metal keeps a private texture when the staging allocation fails") {
    @autoreleasepool {
        Upload upload;
        if (!upload.backend) CALIPER_SKIP_NO_GPU("no Metal device");
        auto& backend = *upload.backend;
        REQUIRE(backend.write_texture(upload.texture, original.data(), original.size()));
        upload.refuse_next_upload();
        upload.check_refusal(backend.write_texture(upload.texture, replacement.data(), replacement.size()));
        upload.check_texture();
    }
}

TEST_CASE("Metal keeps a buffer with a pending read when the staging allocation fails") {
    @autoreleasepool {
        Upload upload;
        if (!upload.backend) CALIPER_SKIP_NO_GPU("no Metal device");
        auto& backend = *upload.backend;
        const auto buffer = backend.create_buffer({original.size(), kCopySrc | kCopyDst, true});
        REQUIRE(buffer);
        REQUIRE(backend.write_buffer(buffer, 0, original.data(), original.size()));

        // The event holds the read until write_buffer returns, independent of GPU speed.
        id<MTLSharedEvent> event = [upload.device.device newSharedEvent];
        REQUIRE((event != nil));
        const auto signal = event.signaledValue + 1;
        Frame frame;
        frame.wait({ExternalSync::Event, (__bridge void*)event, signal});
        frame.copy_buffer_to_texture(buffer, 0, kCopyRowPitchAlign, upload.texture);
        const auto serial = backend.submit(std::move(frame));
        REQUIRE(serial != 0);
        upload.refuse_next_upload();
        const bool accepted = backend.write_buffer(buffer, 0, replacement.data(), replacement.size());
        event.signaledValue = signal;
        upload.check_refusal(accepted);
        REQUIRE(backend.wait(serial));
        const auto* bytes = backend.mapped(buffer);
        REQUIRE(bytes != nullptr);
        CHECK(std::memcmp(bytes, original.data(), original.size()) == 0);
        upload.check_texture();
    }
}

}  // namespace

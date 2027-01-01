// Metal upload lifetimes and the contents of resources after a refused upload.
#include "compute/gfx/metal_backend.h"

#define DOCTEST_CONFIG_IMPLEMENT
#include "support/gpu_skip.h"

#import <Metal/Metal.h>

#include <cstring>
#include <string>
#include <utility>
#include <vector>

CALIPER_GPU_TEST_MAIN()

using namespace caliper_gfx;

// Observe each allocation without extending the lifetime of the buffer.
struct BufferWatch {
    __weak id<MTLBuffer> buffer;
};

@interface UploadDevice : NSObject
@property(strong) id<MTLDevice> device;
@property BOOL refuseNext;
@property(readonly) NSUInteger allocations;
@property(readonly) NSUInteger survivors;
@end

@implementation UploadDevice {
    std::vector<BufferWatch> buffers_;
}
- (id)forwardingTargetForSelector:(SEL)selector { return self.device; }
- (id<MTLBuffer>)newBufferWithBytes:(const void*)bytes length:(NSUInteger)length options:(MTLResourceOptions)options {
    if (!_refuseNext) return [self.device newBufferWithBytes:bytes length:length options:options];
    _refuseNext = NO;
    return nil;
}
- (id<MTLBuffer>)newBufferWithLength:(NSUInteger)length options:(MTLResourceOptions)options {
    if (_refuseNext) {
        _refuseNext = NO;
        return nil;
    }
    id<MTLBuffer> buffer = [self.device newBufferWithLength:length options:options];
    buffers_.push_back({buffer});
    return buffer;
}
- (NSUInteger)allocations { return buffers_.size(); }
- (NSUInteger)survivors {
    NSUInteger count = 0;
    for (const auto& watch : buffers_) count += watch.buffer != nil;
    return count;
}
@end

// Count command requests during a refused write without sending a nil source to the driver.
@interface UploadQueue : NSObject
@property(strong) id<MTLCommandQueue> queue;
@property BOOL watch;
@property NSUInteger attempts;
@end

@implementation UploadQueue
- (id<MTLCommandBuffer>)commandBuffer {
    if (!_watch) return [_queue commandBuffer];
    ++_attempts;
    return nil;
}
- (id<MTLCommandBuffer>)commandBufferWithUnretainedReferences {
    return _watch ? [self commandBuffer] : [_queue commandBufferWithUnretainedReferences];
}
@end

namespace {

// One RGBA8 texel fills the smallest aligned buffer write. Use distinct bytes for the two writes.
const std::vector<uint8_t> original{1, 2, 3, 4}, replacement{5, 6, 7, 8};

struct Upload {
    UploadDevice* device = [UploadDevice new];
    UploadQueue* queue = [UploadQueue new];
    std::unique_ptr<Backend> gfx;
    Texture texture;

    Upload() {
        if (!caliper_test::force_no_gpu()) device.device = MTLCreateSystemDefaultDevice();
        if (!device.device) return;
        queue.queue = [device.device newCommandQueue];
        REQUIRE((queue.queue != nil));
        gfx = make_metal_backend((__bridge void*)device, (__bridge void*)queue);
        REQUIRE(gfx != nullptr);
        // A render target uses private storage even on a device with unified memory.
        texture = gfx->create_texture({1, 1, Format::RGBA8Unorm, kRenderTarget | kCopyDstTex | kCopySrcTex});
        REQUIRE(texture.id);
    }

    void refuse_next_upload() {
        gfx->take_stats();
        device.refuseNext = YES;
        queue.watch = YES;
    }

    void check_refusal(bool accepted) {
        queue.watch = NO;
        CHECK_FALSE(device.refuseNext);
        CHECK_FALSE(accepted);
        CHECK(gfx->last_error().find("staging") != std::string::npos);
        CHECK(queue.attempts == 0);
        const auto stats = gfx->take_stats();
        CHECK(stats.copies == 0);
        CHECK(stats.bytes_copied_from_host == 0);
        CHECK(stats.bytes_copied_on_gpu == 0);
    }

    void check_texture() {
        const auto read = gfx->read_texture(texture, 0, 0, 1, 1);
        REQUIRE(read.id);
        REQUIRE(gfx->wait(gfx->last_use(read)));
        std::vector<uint8_t> bytes;
        REQUIRE(gfx->take_readback(read, &bytes));
        CHECK(bytes == original);
    }
};

TEST_CASE("Metal keeps a private texture when the staging allocation fails") {
    @autoreleasepool {
        Upload upload;
        if (!upload.gfx) CALIPER_SKIP_NO_GPU("no Metal device");
        REQUIRE(upload.gfx->write_texture(upload.texture, original.data(), original.size()));
        upload.refuse_next_upload();
        upload.check_refusal(upload.gfx->write_texture(upload.texture, 0, 0, 1, 1, replacement.data(), replacement.size()));
        upload.check_texture();
    }
}

TEST_CASE("Metal keeps a buffer with a pending read when the staging allocation fails") {
    @autoreleasepool {
        Upload upload;
        if (!upload.gfx) CALIPER_SKIP_NO_GPU("no Metal device");
        auto& gfx = *upload.gfx;
        const auto buffer = gfx.create_buffer({original.size(), kCopySrc | kCopyDst, true});
        REQUIRE(buffer.id);
        REQUIRE(gfx.write_buffer(buffer, 0, original.data(), original.size()));

        // Hold the earlier read until write_buffer returns, independent of GPU speed.
        id<MTLSharedEvent> event = [upload.device.device newSharedEvent];
        REQUIRE((event != nil));
        const auto signal = event.signaledValue + 1;
        Frame frame;
        frame.wait({ExternalSync::Event, (__bridge void*)event, signal});
        frame.copy_buffer_to_texture(buffer, 0, kCopyRowPitchAlign, upload.texture);
        const auto serial = gfx.submit(std::move(frame));
        REQUIRE(serial);
        upload.refuse_next_upload();
        const bool accepted = gfx.write_buffer(buffer, 0, replacement.data(), replacement.size());
        event.signaledValue = signal;
        upload.check_refusal(accepted);
        REQUIRE(gfx.wait(serial));
        const auto* bytes = gfx.mapped(buffer);
        REQUIRE(bytes != nullptr);
        CHECK(std::memcmp(bytes, original.data(), original.size()) == 0);
        upload.check_texture();
    }
}

}  // namespace

TEST_CASE("Metal releases completed uploads and retired slots before the caller drains its pool") {
    @autoreleasepool {
        auto probe = [UploadDevice new];
        if (!caliper_test::force_no_gpu()) probe.device = MTLCreateSystemDefaultDevice();
        if (!probe.device) CALIPER_SKIP_NO_GPU("no Metal device");
        id<MTLCommandQueue> queue = [probe.device newCommandQueue];
        auto gfx = make_metal_backend((__bridge void*)probe, (__bridge void*)queue);
        REQUIRE(gfx != nullptr);

        SUBCASE("a direct write and a mapping borrow a slot") {
            uint32_t value = 1; // One word is the smallest aligned buffer write.
            auto slot = gfx->create_buffer({sizeof(value), kCopyDst, true});
            REQUIRE(slot.id);
            SUBCASE("direct write") { REQUIRE(gfx->write_buffer(slot, 0, &value, sizeof(value))); }
            SUBCASE("mapping") { REQUIRE(gfx->mapped(slot) != nullptr); }
            gfx->release(slot);
            gfx->poll();
            CHECK(probe.allocations == 1);
            CHECK(probe.survivors == 0);
        }

        SUBCASE("each private texture upload uses a fresh staging buffer") {
            constexpr int side = 512; // One MiB of RGBA pixels per upload.
            constexpr int writes = 12; // The original lifetime measurement retained twelve buffers.
            // A render target uses private storage even on a device with unified memory.
            auto texture = gfx->create_texture({side, side, Format::RGBA8Unorm,
                                                kCopyDstTex | kCopySrcTex | kRenderTarget});
            REQUIRE(texture.id);
            std::vector<unsigned char> pixels(side * side * 4);
            NSUInteger first = 0;
            for (int i = 1; i <= writes; ++i) {
                pixels[0] = i; // Distinguish the final copy from all earlier copies.
                REQUIRE(gfx->write_texture(texture, pixels.data(), side * 4));
                // A later serial on the same queue covers the copy.
                Serial serial = gfx->submit(Frame{});
                REQUIRE(serial);
                REQUIRE(gfx->wait(serial));
                REQUIRE_FALSE(gfx->submit_failure(serial, nullptr));
                // Include the queue and texture in the baseline after the first completed copy.
                if (i == 1) first = probe.device.currentAllocatedSize;
            }
            CHECK(probe.allocations == writes);
            CHECK(probe.survivors == 0);
            CHECK(probe.device.currentAllocatedSize <= first);

            auto read = gfx->read_texture(texture, 0, 0, side, side);
            REQUIRE(read.id);
            REQUIRE(gfx->wait(gfx->last_use(read)));
            std::vector<unsigned char> bytes;
            REQUIRE(gfx->take_readback(read, &bytes));
            CHECK(bytes == pixels);
            gfx->release(texture);
        }
    }
}

// The Metal backend must release completed uploads and retired slots within the caller's pool.
#include "compute/gfx/metal_backend.h"

#define DOCTEST_CONFIG_IMPLEMENT
#include "support/gpu_skip.h"

#import <Metal/Metal.h>

#include <vector>

CALIPER_GPU_TEST_MAIN()

using namespace caliper_gfx;

// Observe each allocation without extending the lifetime of the buffer.
struct BufferWatch {
    __weak id<MTLBuffer> buffer;
};

@interface UploadDevice : NSObject
@property(strong) id<MTLDevice> device;
@property(readonly) NSUInteger allocations;
@property(readonly) NSUInteger survivors;
@end

@implementation UploadDevice {
    std::vector<BufferWatch> buffers_;
}
- (id)forwardingTargetForSelector:(SEL)selector { return self.device; }
- (id<MTLBuffer>)newBufferWithLength:(NSUInteger)length options:(MTLResourceOptions)options {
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

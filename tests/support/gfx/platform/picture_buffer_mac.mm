#include "support/gfx/picture_buffer.h"
#include "test_metal_buf.h"

#import <Metal/Metal.h>

#include <doctest/doctest.h>
#include <cstring>

namespace picture_test {

const CaliperDeviceKind device_kind = CALIPER_DEV_METAL;
bool available() { return caliper_test::metal_available(); }

Buffer allocate(const std::vector<uint8_t>& bytes, bool private_storage, bool) {
    auto shared = caliper_test::make_metal_buffer(bytes.data(), bytes.size());
    REQUIRE(shared.mtl_buffer != nullptr);
    if (!private_storage)
        return {shared.mtl_buffer, shared.contents, shared.owner, shared.mtl_buffer, bytes.size(),
                CALIPER_ALLOC_HANDLE_MTLBUFFER};

    // A private buffer has no CPU address. Copy the filler and payload in one blit.
    @autoreleasepool {
        id<MTLBuffer> src = (__bridge id<MTLBuffer>)shared.mtl_buffer;
        id<MTLBuffer> dst = [src.device newBufferWithLength:bytes.size() options:MTLResourceStorageModePrivate];
        REQUIRE(bool(dst != nil));
        id<MTLCommandQueue> queue = [src.device newCommandQueue];
        id<MTLCommandBuffer> cb = [queue commandBuffer];
        id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
        [blit copyFromBuffer:src sourceOffset:0 toBuffer:dst destinationOffset:0 size:bytes.size()];
        [blit endEncoding];
        [cb commit];
        [cb waitUntilCompleted];
        REQUIRE(cb.status == MTLCommandBufferStatusCompleted);
        void* data = (__bridge void*)dst;
        return {data, nullptr, std::make_shared<id<MTLBuffer>>(dst), data, bytes.size(),
                CALIPER_ALLOC_HANDLE_MTLBUFFER};
    }
}

void write_shared(const CaliperTensor& out, const void* bytes, size_t size) {
    std::memcpy(out.data, bytes, size);
}

}  // namespace picture_test

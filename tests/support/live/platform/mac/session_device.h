// The shared Metal buffer must cover the same pages as the client mapping.
#pragma once

#import <Metal/Metal.h>

#include <caliper/live.h>
#include <caliper/tensor.h>
#include <doctest/doctest.h>

namespace live_test {

inline constexpr auto segment_device = CALIPER_DEV_METAL;

inline bool can_write(const CaliperLiveSegmentInfo& info) { return info.mtl_buffer != nullptr; }

inline void fill_slot(const CaliperLiveSegmentInfo& info, size_t offset, size_t length, uint8_t value) {
    id<MTLBuffer> buf = (__bridge id<MTLBuffer>)info.mtl_buffer;
    CHECK(buf.contents == info.host_ptr);
    id<MTLCommandQueue> q = [buf.device newCommandQueue];
    id<MTLCommandBuffer> cb = [q commandBuffer];
    id<MTLBlitCommandEncoder> bl = [cb blitCommandEncoder];
    [bl fillBuffer:buf range:NSMakeRange(offset, length) value:value];
    [bl endEncoding];
    [cb commit];
    [cb waitUntilCompleted];
}

}  // namespace live_test

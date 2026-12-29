// Native point rasterization for the same sprite vertices and pixel checks as Vulkan.
#include "support/gfx/point_sprites.h"

#import <Metal/Metal.h>
#include <doctest/doctest.h>

namespace picture_test {

DrawSprites point_sprites(uint32_t side) {
    id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
    REQUIRE(bool(dev != nil));
    static const char* kSrc = R"(
#include <metal_stdlib>
using namespace metal;
struct P { float4 pos [[position]]; float size [[point_size]]; };
vertex P vs(uint vid [[vertex_id]], constant float4* a [[buffer(0)]]) {
    P o; o.pos = float4(a[vid].x, a[vid].y, 0.5, 1.0); o.size = a[vid].z; return o;
}
fragment float4 fs(P in [[stage_in]]) { return float4(1.0); }
)";
    NSError* err = nil;
    id<MTLLibrary> lib = [dev newLibraryWithSource:@(kSrc) options:nil error:&err];
    REQUIRE_MESSAGE(bool(lib != nil), (err ? err.localizedDescription.UTF8String : "no library"));
    MTLRenderPipelineDescriptor* pd = [MTLRenderPipelineDescriptor new];
    pd.vertexFunction = [lib newFunctionWithName:@"vs"];
    pd.fragmentFunction = [lib newFunctionWithName:@"fs"];
    pd.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm;
    pd.inputPrimitiveTopology = MTLPrimitiveTopologyClassPoint;
    id<MTLRenderPipelineState> ps = [dev newRenderPipelineStateWithDescriptor:pd error:&err];
    REQUIRE(bool(ps != nil));
    MTLTextureDescriptor* td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                  width:side height:side mipmapped:NO];
    td.usage = MTLTextureUsageRenderTarget;
    td.storageMode = MTLStorageModeShared;
    id<MTLTexture> tex = [dev newTextureWithDescriptor:td];
    id<MTLCommandQueue> q = [dev newCommandQueue];
    return [=](const std::vector<float>& verts, std::vector<uint8_t>& px) {
        @autoreleasepool {
            MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor renderPassDescriptor];
            rp.colorAttachments[0].texture = tex;
            rp.colorAttachments[0].loadAction = MTLLoadActionClear;
            rp.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
            rp.colorAttachments[0].storeAction = MTLStoreActionStore;
            id<MTLBuffer> vb = [dev newBufferWithBytes:verts.data() length:verts.size() * 4 options:MTLResourceStorageModeShared];
            id<MTLCommandBuffer> cb = [q commandBuffer];
            id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rp];
            [enc setRenderPipelineState:ps];
            [enc setVertexBuffer:vb offset:0 atIndex:0];
            [enc drawPrimitives:MTLPrimitiveTypePoint vertexStart:0 vertexCount:verts.size() / 4];
            [enc endEncoding];
            [cb commit];
            [cb waitUntilCompleted];
            [tex getBytes:px.data() bytesPerRow:side * 4 fromRegion:MTLRegionMake2D(0, 0, side, side) mipmapLevel:0];
        }
    };
}

}  // namespace picture_test

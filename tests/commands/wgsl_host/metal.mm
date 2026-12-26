// The same expected.json supplies the input and result of each CUDA and Metal dispatch.
#define DOCTEST_CONFIG_IMPLEMENT
#include "support/gpu_skip.h"
#include <caliper/wgsl.h>
#import <Metal/Metal.h>
#include <nlohmann/json.hpp>
#include <simd/simd.h>

#include <array>
#include <cstdint>
#include <iostream>
#include <fstream>
#include <memory>
#include <vector>

namespace {

using nlohmann::json;

void dispatch(id<MTLCommandQueue> queue, const json& test, json& result) {
    const auto entry = test.at("entry").get<std::string>();
    const auto source = test.at("source").get<std::string>();
    caliper_wgsl_options options;
    caliper_wgsl_options_init(&options);
    options.entry_point = entry.c_str();
    caliper_wgsl_error error{};
    caliper_wgsl_module* raw = nullptr;
    const auto status = caliper_wgsl_module_create(source.data(), source.size(), &options, &raw, &error);
    std::unique_ptr<caliper_wgsl_module, decltype(&caliper_wgsl_module_destroy)> module(raw, caliper_wgsl_module_destroy);
    const std::string reason = error.message ? error.message : "";
    caliper_wgsl_error_free(&error);
    REQUIRE_MESSAGE(status == CALIPER_WGSL_OK, reason);

    caliper_wgsl_entry_point point{};
    REQUIRE(caliper_wgsl_module_entry_point(raw, 0, &point) == CALIPER_WGSL_OK);
    caliper_wgsl_buffer text{};
    const auto translated = caliper_wgsl_translate_msl(raw, entry.c_str(), CALIPER_WGSL_STAGE_COMPUTE, &text, &error);
    const std::string refusal = error.message ? error.message : "";
    caliper_wgsl_error_free(&error);
    REQUIRE_MESSAGE(translated == CALIPER_WGSL_OK, refusal);
    NSString* msl = [[NSString alloc] initWithBytes:text.data length:text.size encoding:NSUTF8StringEncoding];
    caliper_wgsl_buffer_free(&text);

    // Use the library's MSL version and the safe math of the graphics layer.
    MTLCompileOptions* compile = [MTLCompileOptions new];
    compile.languageVersion = MTLLanguageVersion2_4;
    if (@available(macOS 15.0, *)) compile.mathMode = MTLMathModeSafe;
    else compile.fastMathEnabled = NO;
    NSError* err = nil;
    id<MTLLibrary> library = [queue.device newLibraryWithSource:msl options:compile error:&err];
    REQUIRE_MESSAGE(bool(library), err.localizedDescription.UTF8String);
    id<MTLFunction> function = [library newFunctionWithName:@(entry.c_str())];
    REQUIRE(bool(function));
    MTLComputePipelineReflection* reflection = nil;
    id<MTLComputePipelineState> pipeline = [queue.device newComputePipelineStateWithFunction:function
        options:MTLPipelineOptionBindingInfo reflection:&reflection error:&err];
    REQUIRE_MESSAGE(bool(pipeline), err.localizedDescription.UTF8String);
    id<MTLCommandBuffer> command = [queue commandBuffer];
    id<MTLComputeCommandEncoder> encoder = [command computeCommandEncoder];
    [encoder setComputePipelineState:pipeline];
    // Naga emits one threadgroup argument per workgroup variable. Metal requires
    // each allocation to be a multiple of 16 bytes, the size of a uint4.
    for (id<MTLBinding> binding in reflection.bindings) {
        if (binding.type != MTLBindingTypeThreadgroupMemory) continue;
        id<MTLThreadgroupBinding> memory = (id<MTLThreadgroupBinding>)binding;
        const auto length = __builtin_align_up(memory.threadgroupMemoryDataSize, sizeof(simd_uint4));
        [encoder setThreadgroupMemoryLength:length atIndex:memory.index];
    }
    const auto& before = test.at("before");
    REQUIRE(caliper_wgsl_module_binding_count(raw) == before.size());
    std::vector<id<MTLBuffer>> buffers;
    std::vector<uint32_t> sizes;
    for (size_t i = 0; i < before.size(); ++i) {
        caliper_wgsl_binding binding{};
        REQUIRE(caliper_wgsl_module_binding(raw, i, &binding) == CALIPER_WGSL_OK);
        const auto data = before[i].get<std::vector<uint8_t>>();
        const auto bytes = data.size();
        id<MTLBuffer> buffer = [queue.device newBufferWithBytes:data.data() length:bytes options:MTLResourceStorageModeShared];
        REQUIRE(bool(buffer));
        buffers.push_back(buffer);
        [encoder setBuffer:buffer offset:0 atIndex:binding.metal_index];
        if (binding.kind == CALIPER_WGSL_BINDING_STORAGE_BUFFER) sizes.push_back(bytes);
    }
    // The sizes buffer precedes the first vertex buffer in the Metal binding map of wgsl.h.
    [encoder setBytes:sizes.data() length:sizes.size() * sizeof(uint32_t) atIndex:options.metal_vertex_buffer_base - 1];
    const auto grid = test.at("groups").get<std::array<uint32_t, 3>>();
    const auto* local = point.workgroup_size;
    [encoder dispatchThreadgroups:MTLSizeMake(grid[0], grid[1], grid[2])
            threadsPerThreadgroup:MTLSizeMake(local[0], local[1], local[2])];
    [encoder endEncoding];
    [command commit];
    [command waitUntilCompleted];
    REQUIRE_MESSAGE(command.status == MTLCommandBufferStatusCompleted, command.error.localizedDescription.UTF8String);

    for (const auto buffer : buffers) {
        const auto* data = static_cast<const uint8_t*>(buffer.contents);
        result.push_back(std::vector<uint8_t>(data, data + buffer.length));
    }
}

}  // namespace

TEST_CASE("Metal gives the defined results of the CUDA program set") {
    @autoreleasepool {
        id<MTLDevice> device = caliper_test::force_no_gpu() ? nil : MTLCreateSystemDefaultDevice();
        if (!device) { CALIPER_SKIP_NO_GPU("no Metal device"); }
        id<MTLCommandQueue> queue = [device newCommandQueue];
        REQUIRE(bool(queue));
        const auto cases = json::parse(std::cin);
        json results;
        REQUIRE_FALSE(cases.empty());
        for (const auto& item : cases.items()) {
            @autoreleasepool {
                INFO(item.key());
                dispatch(queue, item.value(), results[item.key()]);
            }
        }
        std::ofstream output("metal.json");
        output << results;
        REQUIRE(output.good());
    }
}

CALIPER_GPU_TEST_MAIN()

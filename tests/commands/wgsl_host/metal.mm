// Runs the cases of expected.json on Metal, through the graphics layer that the product uses. The
// standard input holds the cases of metal.py, and metal.json receives the bytes after each run.
#define DOCTEST_CONFIG_IMPLEMENT
#include "support/gpu_skip.h"
#include "compute/gfx/metal_backend.h"

#include "run.h"

#import <Metal/Metal.h>
#include <nlohmann/json.hpp>

#include <array>
#include <fstream>
#include <iostream>

using namespace wgsl_host;
using nlohmann::json;

TEST_CASE("Metal gives the defined results of the CUDA program set") {
    id<MTLDevice> device = caliper_test::force_no_gpu() ? nil : MTLCreateSystemDefaultDevice();
    if (!device) { CALIPER_SKIP_NO_GPU("no Metal device"); }
    const auto backend = gfx::make_metal_backend((__bridge void*)device);
    REQUIRE(bool(backend));
    const auto allocate = [&](uint64_t bytes) {
        id<MTLBuffer> buffer = [device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
        require(buffer != nil, "Metal has no memory for a buffer");
        Shared shared;
        shared.host = static_cast<char*>(gfx::metal_buffer_contents((__bridge void*)buffer));
        shared.size = bytes;
        shared.memory.kind = gfx::ExternalKind::NativeBuffer;
        shared.memory.size = bytes;
        shared.memory.owner = std::shared_ptr<void>((__bridge_retained void*)buffer, [](void* held) { CFRelease(held); });
        shared.memory.handle = shared.memory.owner.get();
        return shared;
    };
    const auto cases = json::parse(std::cin);
    REQUIRE_FALSE(cases.empty());
    json results;
    for (const auto& item : cases.items()) {
        const std::string name = item.key();
        const json& test = item.value();
        INFO(name);
        std::vector<std::string> data;
        for (const auto& bytes : test.at("before").get<std::vector<std::vector<uint8_t>>>())
            data.emplace_back(bytes.begin(), bytes.end());
        const auto grid = test.at("groups").get<std::array<uint32_t, 3>>();
        const Module module = compile(test.at("source"), test.at("entry"));
        for (const auto& after : run(*backend, allocate, module.get(), grid.data(), data))
            results[name].push_back(std::vector<uint8_t>(after.begin(), after.end()));
    }
    std::ofstream output("metal.json");
    output << results;
    REQUIRE(output.good());
}

CALIPER_GPU_TEST_MAIN()

// Runs one program of the set through the graphics layer, for devices.cpp and metal.mm. The
// buffers are memory that the host and the device share, with 64 bytes behind each one that no
// program may change. A failure throws std::runtime_error. One thread at a time.
#pragma once
#include "compute/gfx/gfx.h"

#include "compute/wgsl/include/caliper/wgsl.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace wgsl_host {

namespace gfx = caliper_gfx;

constexpr uint64_t kGuard = 64;

inline void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

// One allocation: how a backend imports it, and its bytes on the host.
struct Shared {
    gfx::ExternalMemory memory;
    char* host = nullptr;
    uint64_t size = 0;
};
using Allocate = std::function<Shared(uint64_t bytes)>;

using Module = std::unique_ptr<caliper_wgsl_module, decltype(&caliper_wgsl_module_destroy)>;

inline Module compile(const std::string& source, const std::string& entry) {
    caliper_wgsl_options options;
    caliper_wgsl_options_init(&options);
    options.entry_point = entry.c_str();
    caliper_wgsl_module* module = nullptr;
    caliper_wgsl_error refused{};
    const auto status = caliper_wgsl_module_create(source.data(), source.size(), &options, &module, &refused);
    Module owner(module, caliper_wgsl_module_destroy);
    const std::string report = refused.report ? refused.report : "the compiler refused the source";
    caliper_wgsl_error_free(&refused);
    require(status == CALIPER_WGSL_OK, report);
    return owner;
}

// Dispatches the one entry of the module over the grid. `data` has the bytes of each binding in
// (group, binding) order, and the result has the bytes after the run.
inline std::vector<std::string> run(gfx::Backend& backend, const Allocate& allocate, caliper_wgsl_module* module,
                                    const uint32_t* grid, std::vector<std::string> data) {
    const std::string name = backend.caps().backend;
    caliper_wgsl_entry_point entry{};
    require(caliper_wgsl_module_entry_point(module, 0, &entry) == CALIPER_WGSL_OK, "the source has no such entry");
    require(caliper_wgsl_module_binding_count(module) == data.size(), "a binding has no data");

    gfx::Frame frame;
    std::vector<gfx::BindingDesc> bindings;
    std::vector<gfx::BindGroupDesc> groups;
    std::vector<Shared> pages(data.size());
    std::vector<gfx::Buffer> buffers;
    std::vector<uint32_t> offsets;
    for (size_t i = 0; i < data.size(); ++i) {
        caliper_wgsl_binding b{};
        require(caliper_wgsl_module_binding(module, i, &b) == CALIPER_WGSL_OK, "a binding has no description");
        gfx::BindingDesc desc;
        desc.group = uint8_t(b.group);
        desc.binding = uint8_t(b.binding);
        desc.stages = gfx::kStageCompute;
        desc.size = uint32_t(b.size);
        desc.msl_index = uint8_t(b.metal_index);
        gfx::BindEntry bound;
        bound.binding = b.binding;
        bound.size = data[i].size();
        if (b.kind == CALIPER_WGSL_BINDING_UNIFORM_BUFFER) {
            desc.dynamic = true;
            bound.buffer = gfx::kArena;
            offsets.push_back(frame.uniform(data[i].data(), uint32_t(data[i].size())));
        } else {
            const bool writes = b.access & CALIPER_WGSL_ACCESS_WRITE;
            desc.type = writes ? gfx::BindingType::StorageReadWrite : gfx::BindingType::Storage;
            Shared& page = pages[i] = allocate(data[i].size() + kGuard);
            std::memset(page.host, 0xa5, size_t(page.size));
            std::memcpy(page.host, data[i].data(), data[i].size());
            page.memory.usage = gfx::kStorage;
            page.memory.allow_copy = false;
            page.memory.read_only = !writes;
            const auto imported = backend.import_buffer(page.memory);
            require(bool(imported.buffer), imported.reason);
            buffers.push_back(bound.buffer = imported.buffer);
        }
        bindings.push_back(desc);
        if (groups.empty() || groups.back().group != b.group) {
            groups.emplace_back();
            groups.back().group = b.group;
        }
        groups.back().entries[groups.back().entry_count++] = bound;
    }

    caliper_wgsl_buffer text{};
    caliper_wgsl_error refused{};
    const auto status =
        name == "cuda" ? caliper_wgsl_translate_cuda(module, entry.name, &text, &refused)
                       : (name == "metal" ? caliper_wgsl_translate_msl : caliper_wgsl_translate_spirv)(
                             module, entry.name, CALIPER_WGSL_STAGE_COMPUTE, &text, &refused);
    const std::unique_ptr<caliper_wgsl_buffer, decltype(&caliper_wgsl_buffer_free)> text_owner(&text, caliper_wgsl_buffer_free);
    require(status == CALIPER_WGSL_OK, refused.report ? refused.report : "the writer refused the program");
    std::vector<uint32_t> spirv(text.size / 4);
    std::memcpy(spirv.data(), text.data, 4 * spirv.size());
    gfx::EntryDesc declared{entry.name, gfx::kStageCompute,
                            {uint16_t(entry.workgroup_size[0]), uint16_t(entry.workgroup_size[1]),
                             uint16_t(entry.workgroup_size[2])}};
    gfx::ProgramDesc desc;
    desc.entries = &declared;
    desc.entry_count = 1;
    desc.bindings = bindings.data();
    desc.binding_count = uint8_t(bindings.size());
    if (name == "cuda") desc.cuda = reinterpret_cast<const char*>(text.data);
    else if (name == "metal") desc.msl = reinterpret_cast<const char*>(text.data);
    else desc.spirv = spirv.data(), desc.spirv_bytes = uint32_t(4 * spirv.size());
    const auto program = backend.create_program(desc);
    require(bool(program), backend.last_error());
    const auto pipeline = backend.create_compute_pipeline({program, entry.name});
    require(bool(pipeline), backend.last_error());
    std::vector<gfx::BindGroup> bound(gfx::kMaxBindGroups);
    for (auto& group : groups) {
        group.program = program;
        bound[group.group] = backend.create_bind_group(group);
        require(bool(bound[group.group]), backend.last_error());
    }

    std::string error;
    frame.dispatch(pipeline, {bound.data(), groups.empty() ? 0u : groups.back().group + 1u},
                   {offsets.data(), offsets.size()}, grid[0], grid[1], grid[2]);
    const auto serial = backend.submit(std::move(frame));
    require(serial != 0 && backend.wait(serial), backend.last_error());
    require(!backend.submit_failure(serial, &error, nullptr), error);
    for (size_t i = 0; i < data.size(); ++i) {
        const Shared& page = pages[i];
        if (!page.host) continue;
        require(std::all_of(page.host + data[i].size(), page.host + page.size, [](char c) { return uint8_t(c) == 0xa5; }),
                name + " wrote behind binding " + std::to_string(i));
        data[i].assign(page.host, data[i].size());
    }
    for (const auto group : bound) if (group) backend.release(group);
    backend.release(pipeline);
    backend.release(program);
    for (const auto buffer : buffers) backend.release(buffer);
    backend.poll();
    return data;
}

}  // namespace wgsl_host

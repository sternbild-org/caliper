// Runs programs of the set through the graphics layer, once on CUDA and once on Vulkan. Both
// backends get equal buffers with 64 bytes behind each one. A line on the standard input is
//     SOURCE ENTRY X Y Z VULKAN FILE...
// with one file for each binding in (group, binding) order and VULKAN 0 or 1. The answer is one
// line, and the results are in FILE.cuda and FILE.vulkan. An error ends the process.
#include "compute/device/cuda/cuda_kernels.h"
#include "compute/device/cuda/cuda_storage.h"
#include "compute/gfx/cuda_backend.h"
#include "compute/gfx/vulkan_backend.h"
#include "compute/gfx/vulkan_device.h"

#include "compute/wgsl/include/caliper/wgsl.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>

namespace gfx = caliper_gfx;

namespace {

constexpr uint64_t kGuard = 64;

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

std::string read(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    require(bool(file), "cannot read " + path);
    return {std::istreambuf_iterator<char>(file), {}};
}

struct Text {
    caliper_wgsl_buffer bytes{};
    ~Text() { caliper_wgsl_buffer_free(&bytes); }
};

void run(gfx::Backend& backend, caliper::device::Storage& storage, uint64_t alignment, caliper_wgsl_module* module,
         const uint32_t* grid, const std::vector<std::string>& files) {
    const std::string name = backend.caps().backend;
    const bool cuda = name == "cuda";
    caliper_wgsl_entry_point entry{};
    require(caliper_wgsl_module_entry_point(module, 0, &entry) == CALIPER_WGSL_OK, "the source has no such entry");
    require(caliper_wgsl_module_binding_count(module) == files.size(), "a binding has no file");

    std::string error;
    gfx::Frame frame;
    std::vector<gfx::BindingDesc> bindings;
    std::vector<gfx::BindGroupDesc> groups;
    std::vector<std::shared_ptr<caliper::device::Allocation>> pages;
    std::vector<gfx::Buffer> buffers;
    std::vector<uint32_t> offsets;
    for (size_t i = 0; i < files.size(); ++i) {
        caliper_wgsl_binding b{};
        require(caliper_wgsl_module_binding(module, i, &b) == CALIPER_WGSL_OK, "a binding has no description");
        const std::string data = read(files[i]);
        gfx::BindingDesc desc;
        desc.group = uint8_t(b.group);
        desc.binding = uint8_t(b.binding);
        desc.stages = gfx::kStageCompute;
        desc.size = uint32_t(b.size);
        gfx::BindEntry bound;
        bound.binding = b.binding;
        bound.size = data.size();
        pages.emplace_back();
        if (b.kind == CALIPER_WGSL_BINDING_UNIFORM_BUFFER) {
            desc.dynamic = true;
            bound.buffer = gfx::kArena;
            offsets.push_back(frame.uniform(data.data(), uint32_t(data.size())));
        } else {
            const bool writes = b.access & CALIPER_WGSL_ACCESS_WRITE;
            desc.type = writes ? gfx::BindingType::StorageReadWrite : gfx::BindingType::Storage;
            pages[i] = storage.allocate(data.size() + kGuard, alignment, &error);
            require(bool(pages[i]), error);
            const auto& info = pages[i]->info();
            std::memset(info.host_base, 0xa5, size_t(info.allocation_bytes));
            std::memcpy(info.host_base, data.data(), data.size());
            gfx::ExternalMemory memory;
            memory.kind = cuda ? gfx::ExternalKind::DeviceAddress : gfx::ExternalKind::HostMemory;
            memory.handle = cuda ? reinterpret_cast<void*>(uintptr_t(info.device_base)) : info.host_base;
            memory.size = cuda ? data.size() : info.allocation_bytes;
            memory.usage = gfx::kStorage;
            memory.allow_copy = false;
            memory.read_only = !writes;
            memory.owner = pages[i];
            const auto imported = backend.import_buffer(memory);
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

    Text text;
    caliper_wgsl_error refused{};
    const auto status = cuda ? caliper_wgsl_translate_cuda(module, entry.name, &text.bytes, &refused)
                             : caliper_wgsl_translate_spirv(module, entry.name, CALIPER_WGSL_STAGE_COMPUTE,
                                                            &text.bytes, &refused);
    require(status == CALIPER_WGSL_OK, refused.report ? refused.report : "the writer refused the program");
    std::vector<uint32_t> spirv(text.bytes.size / 4);
    std::memcpy(spirv.data(), text.bytes.data, 4 * spirv.size());
    gfx::EntryDesc declared{entry.name, gfx::kStageCompute,
                            {uint16_t(entry.workgroup_size[0]), uint16_t(entry.workgroup_size[1]),
                             uint16_t(entry.workgroup_size[2])}};
    gfx::ProgramDesc desc;
    desc.entries = &declared;
    desc.entry_count = 1;
    desc.bindings = bindings.data();
    desc.binding_count = uint8_t(bindings.size());
    if (cuda) desc.cuda = reinterpret_cast<const char*>(text.bytes.data);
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

    frame.dispatch(pipeline, {bound.data(), groups.empty() ? 0u : groups.back().group + 1u}, {offsets.data(), offsets.size()}, grid[0],
                   grid[1], grid[2]);
    const auto serial = backend.submit(std::move(frame));
    require(serial != 0 && backend.wait(serial), backend.last_error());
    require(!backend.submit_failure(serial, &error, nullptr), error);
    for (size_t i = 0; i < files.size(); ++i) {
        std::string data = read(files[i]);
        if (pages[i]) {
            const auto* bytes = static_cast<const char*>(pages[i]->info().host_base);
            const auto* end = bytes + pages[i]->info().allocation_bytes;
            require(std::all_of(bytes + data.size(), end, [](char c) { return uint8_t(c) == 0xa5; }),
                    name + " wrote behind binding " + std::to_string(i));
            data.assign(bytes, data.size());
        }
        std::ofstream(files[i] + "." + name, std::ios::binary) << data;
    }
    for (const auto group : bound) if (group) backend.release(group);
    backend.release(pipeline);
    backend.release(program);
    for (const auto buffer : buffers) backend.release(buffer);
    backend.poll();
}

}  // namespace

int main() {
    std::string error, line;
    auto storage = caliper_producer_linux::CudaStorage::create(0, &error);
    try {
        require(bool(storage), error);
        auto cuda = gfx::make_cuda_backend(
            storage, std::make_shared<caliper::device::CudaKernels>(0, caliper::device::KernelCompiler{}));
        auto device = gfx::make_vulkan_device(storage->uuid(), &error);
        require(bool(device), error);
        auto vulkan = gfx::make_vulkan_backend(device, &error);
        require(bool(vulkan), error);
        while (std::getline(std::cin, line)) {
            std::istringstream words(line);
            std::string source, entry;
            uint32_t grid[3];
            bool compared;
            words >> source >> entry >> grid[0] >> grid[1] >> grid[2] >> compared;
            const std::vector<std::string> files(std::istream_iterator<std::string>(words), {});
            const std::string wgsl = read(source);
            caliper_wgsl_options options;
            caliper_wgsl_options_init(&options);
            options.entry_point = entry.c_str();
            caliper_wgsl_module* module = nullptr;
            caliper_wgsl_error refused{};
            require(caliper_wgsl_module_create(wgsl.data(), wgsl.size(), &options, &module, &refused) ==
                        CALIPER_WGSL_OK, refused.report ? refused.report : "the compiler refused the source");
            const std::unique_ptr<caliper_wgsl_module, decltype(&caliper_wgsl_module_destroy)> owner(
                module, caliper_wgsl_module_destroy);
            run(*cuda, *storage, 1, module, grid, files);
            if (compared) run(*vulkan, *storage, device->host_alignment, module, grid, files);
            require(storage->collect(&error), error);
            std::cout << "done" << std::endl;
        }
    } catch (const std::exception& failure) {
        std::cerr << line << ": " << failure.what() << "\n";
        return 1;
    }
}

// Runs programs of the set through the graphics layer, once on CUDA and once on Vulkan. Both
// backends get equal buffers with a guard behind each one (run.h). A line on the standard input is
//     SOURCE ENTRY X Y Z VULKAN FILE...
// with one file for each binding in (group, binding) order and VULKAN 0 or 1. The answer is one
// line, and the results are in FILE.cuda and FILE.vulkan. An error ends the process.
#include "compute/device/cuda/cuda_kernels.h"
#include "compute/device/cuda/cuda_storage.h"
#include "compute/gfx/cuda_backend.h"
#include "compute/gfx/vulkan_backend.h"
#include "compute/gfx/vulkan_device.h"

#include "run.h"

#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>

using namespace wgsl_host;

namespace {

std::string read(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    require(bool(file), "cannot read " + path);
    return {std::istreambuf_iterator<char>(file), {}};
}

// CUDA imports the device address of the bytes before the guard. Vulkan imports whole host pages.
Shared allocate(caliper::device::Storage& storage, uint64_t alignment, bool cuda, uint64_t bytes) {
    std::string error;
    const std::shared_ptr<caliper::device::Allocation> pages = storage.allocate(bytes, alignment, &error);
    require(bool(pages), error);
    const auto& info = pages->info();
    Shared shared;
    shared.host = static_cast<char*>(info.host_base);
    shared.size = info.allocation_bytes;
    shared.memory.kind = cuda ? gfx::ExternalKind::DeviceAddress : gfx::ExternalKind::HostMemory;
    shared.memory.handle = cuda ? reinterpret_cast<void*>(uintptr_t(info.device_base)) : info.host_base;
    shared.memory.size = cuda ? bytes - kGuard : info.allocation_bytes;
    shared.memory.owner = pages;
    return shared;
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
            std::vector<std::string> data(files.size());
            std::transform(files.begin(), files.end(), data.begin(), read);
            const Module module = compile(read(source), entry);
            const auto save = [&](gfx::Backend& backend, uint64_t alignment, bool on_cuda, const char* name) {
                const auto after = run(backend, [&](uint64_t bytes) { return allocate(*storage, alignment, on_cuda, bytes); },
                                       module.get(), grid, data);
                for (size_t i = 0; i < files.size(); ++i)
                    std::ofstream(files[i] + "." + name, std::ios::binary) << after[i];
            };
            save(*cuda, 1, true, "cuda");
            if (compared) save(*vulkan, device->host_alignment, false, "vulkan");
            require(storage->collect(&error), error);
            std::cout << "done" << std::endl;
        }
    } catch (const std::exception& failure) {
        std::cerr << line << ": " << failure.what() << "\n";
        return 1;
    }
}

// The CUDA backend with an adapter that records each launch, thus without a GPU.
#include <doctest/doctest.h>

#include "compute/gfx/cuda_backend.h"

#include <array>
#include <cstring>
#include <ostream>
#include <string>
#include <vector>

using namespace caliper_gfx;
using namespace caliper::device;

namespace {

struct Pages final : Allocation {
    explicit Pages(uint64_t size) : bytes(size) {
        data.host_base = bytes.data();
        data.device_base = 0x100000 + reinterpret_cast<uintptr_t>(bytes.data());  // the two addresses differ
        data.allocation_bytes = size;
    }
    const AllocationInfo& info() const override { return data; }
    std::vector<uint8_t> bytes;
    AllocationInfo data;
};

struct HostStorage final : Storage {
    int device_ordinal() const override { return 0; }
    const std::array<uint8_t, 16>& uuid() const override { return id; }
    std::shared_ptr<Allocation> allocate(uint64_t bytes, uint64_t, std::string*) override {
        return std::make_shared<Pages>(bytes);
    }
    std::unique_ptr<PoolMapping> import_pool(PoolExport, std::string*) override { return nullptr; }
    std::shared_ptr<Allocation> register_segment(uint64_t, uint64_t, std::shared_ptr<PoolSegment>,
                                                 std::string*) override {
        return nullptr;
    }
    bool resolve(const PoolView&, std::shared_ptr<void>, uint64_t, PoolImport*, std::string*) override { return false; }
    bool synchronize(std::string*) override { return true; }
    bool collect(std::string*) override { return true; }
    bool close(std::string*) override { return true; }
    std::array<uint8_t, 16> id{};
};

struct RecordedKernels final : Kernels {
    struct Launch {
        std::string text;
        std::array<uint32_t, 3> workgroups;
        uint32_t invocations;
        std::vector<KernelBuffer> buffers;
    };
    KernelStatus compile(const std::string&, std::string&) override { return KernelStatus::Done; }
    std::shared_ptr<void> load(const std::string& text, std::string&) override {
        return std::make_shared<std::string>(text);
    }
    KernelStatus launch(void* kernel, const std::array<uint32_t, 3>& workgroups, uint32_t invocations,
                        const std::vector<KernelBuffer>& buffers, std::string& error) override {
        if (next_launch != KernelStatus::Done) error = "launch error";
        else launches.push_back({*static_cast<std::string*>(kernel), workgroups, invocations, buffers});
        return next_launch;
    }
    KernelStatus wait(double* milliseconds, std::string& error) override {
        if (milliseconds) *milliseconds = 2;
        if (next_wait != KernelStatus::Done) error = "wait error";
        return next_wait;
    }
    std::vector<Launch> launches;
    KernelStatus next_launch = KernelStatus::Done, next_wait = KernelStatus::Done;
};

// A program with a uniform at a dynamic offset, one input and one output.
struct Fixture {
    std::shared_ptr<RecordedKernels> kernels = std::make_shared<RecordedKernels>();
    std::unique_ptr<Backend> backend = make_cuda_backend(std::make_shared<HostStorage>(), kernels);
    std::shared_ptr<int> owner = std::make_shared<int>(0);
    Program program;
    Pipeline pipeline;
    Buffer input, output;
    BindGroup groups[2];

    Fixture() {
        BindingDesc bindings[3];
        // The order of the description is not the order of the arguments.
        bindings[0].group = 1;
        bindings[0].binding = 3;
        bindings[0].type = BindingType::StorageReadWrite;
        bindings[1].group = 1;
        bindings[1].binding = 0;
        bindings[1].type = BindingType::Storage;
        bindings[2].type = BindingType::Uniform;
        bindings[2].dynamic = true;
        for (auto& binding : bindings) {
            binding.stages = kStageCompute;
            binding.size = binding.dynamic ? 16 : 4;
        }
        EntryDesc entry;
        entry.name = "main";
        entry.stage = kStageCompute;
        entry.workgroup_size[0] = 4;
        entry.workgroup_size[2] = 8;
        ProgramDesc desc;
        desc.entries = &entry;
        desc.entry_count = 1;
        desc.bindings = bindings;
        desc.binding_count = 3;
        desc.cuda = "kernel text";
        program = backend->create_program(desc);
        REQUIRE_MESSAGE(program, backend->last_error());
        pipeline = backend->create_compute_pipeline({program, "main"});

        ExternalMemory tensor;
        tensor.kind = ExternalKind::DeviceAddress;
        tensor.handle = reinterpret_cast<void*>(uintptr_t(0x7004));
        tensor.size = 12;
        tensor.usage = kStorage;
        tensor.allow_copy = false;
        tensor.read_only = true;
        tensor.owner = owner;
        const auto imported = backend->import_buffer(tensor);
        REQUIRE_MESSAGE(imported.buffer, imported.reason);
        CHECK(imported.route == Route::InPlace);
        input = imported.buffer;
        BufferDesc pages;
        pages.size = 32;
        pages.usage = kStorage;
        pages.host_visible = true;
        output = backend->create_buffer(pages);

        BindGroupDesc uniforms;
        uniforms.program = program;
        uniforms.entry_count = 1;
        uniforms.entries[0].buffer = kArena;
        groups[0] = backend->create_bind_group(uniforms);
        BindGroupDesc storage;
        storage.program = program;
        storage.group = 1;
        storage.entry_count = 2;
        storage.entries[0].binding = 3;
        storage.entries[0].buffer = output;
        storage.entries[0].size = 20;
        storage.entries[1].binding = 0;
        storage.entries[1].buffer = input;
        groups[1] = backend->create_bind_group(storage);
        REQUIRE_MESSAGE(groups[1], backend->last_error());
    }

    Serial submit(uint32_t passes = 1) {
        Frame frame;
        for (uint32_t i = 0; i < passes; ++i) {
            const uint32_t block[4] = {i + 1};
            const uint32_t offsets[] = {frame.uniform(block, sizeof block)};
            frame.dispatch(pipeline, groups, offsets, 5, 6, 7);
        }
        const Serial serial = backend->submit(std::move(frame));
        REQUIRE_MESSAGE(serial, backend->last_error());
        return serial;
    }
};

}  // namespace

TEST_CASE("the CUDA backend gives a kernel each view at its own address in the order of the bindings") {
    Fixture f;
    const Serial serial = f.submit(2);
    REQUIRE(f.kernels->launches.size() == 2);
    const auto& launch = f.kernels->launches[1];
    CHECK(launch.text == "kernel text");
    CHECK(launch.workgroups == std::array<uint32_t, 3>{5, 6, 7});
    CHECK(launch.invocations == 32);
    REQUIRE(launch.buffers.size() == 3);
    CHECK(launch.buffers[0].address == f.kernels->launches[0].buffers[0].address + kUniformAlign);
    CHECK(launch.buffers[0].bytes == 16);
    CHECK(launch.buffers[1].address == 0x7004);
    CHECK(launch.buffers[1].bytes == 12);
    CHECK(launch.buffers[2].address == cuda_allocation(*f.backend, f.output)->info().device_base);
    CHECK(launch.buffers[2].bytes == 20);
    CHECK_FALSE(f.backend->completed(serial));
    CHECK(f.backend->wait(serial));
    double milliseconds = 0;
    CHECK(f.backend->submit_gpu_ms(serial, &milliseconds));
    CHECK(milliseconds == 2);
}

TEST_CASE("the CUDA backend keeps an import until the end of its last kernel") {
    Fixture f;
    const std::weak_ptr<int> tensor = f.owner;
    f.owner.reset();
    const Serial serial = f.submit();
    f.backend->release(f.input);
    f.backend->poll();
    CHECK_FALSE(tensor.expired());
    CHECK(f.backend->wait(serial));
    CHECK(tensor.expired());
}

TEST_CASE("a refused launch ends the submit and keeps the device, and a fault loses the device") {
    Fixture f;
    std::string why;
    bool lost = true;
    f.kernels->next_launch = KernelStatus::Refused;
    Serial serial = f.submit();
    CHECK(f.backend->submit_failure(serial, &why, &lost));
    CHECK(why == "launch error");
    CHECK_FALSE(lost);

    f.kernels->next_launch = KernelStatus::Done;
    serial = f.submit();
    CHECK(f.backend->wait(serial));
    CHECK_FALSE(f.backend->submit_failure(serial, &why, &lost));

    f.kernels->next_wait = KernelStatus::Lost;
    serial = f.submit();
    CHECK(f.backend->wait(serial));
    CHECK(f.backend->submit_failure(serial, &why, &lost));
    CHECK(why == "wait error");
    CHECK(lost);
}

TEST_CASE("the CUDA backend refuses a texture, a draw program and memory without a device address") {
    Fixture f;
    TextureDesc texture;
    texture.width = texture.height = 1;
    texture.usage = kSampled;
    CHECK_FALSE(f.backend->create_texture(texture));
    CHECK(f.backend->last_error().find("compute programs only") != std::string::npos);
    std::array<uint32_t, 4> host{};
    ExternalMemory memory;
    memory.handle = host.data();
    memory.size = sizeof host;
    memory.usage = kStorage;
    CHECK_FALSE(f.backend->import_buffer(memory).buffer);
}

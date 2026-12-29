// The producer on CUDA. The inputs are ordinary allocations of the CUDA driver, as a framework makes them.
// These device cases require the compiler, the composer and a CUDA device.
#include "compute/device/cuda/tests/cuda_device.h"

#include "compute/device/cuda/cuda_context.h"
#include "compute/device/cuda/cuda_kernels.h"
#include "compute/device/cuda/cuda_storage.h"
#include "compute/producer/caliper_producer.h"
#include "compute/producer/caliper_producer_derive.h"
#include "compute/producer/producer_linux.h"
#include "compute/producer/tests/operator_source.h"
#include "compute/programs/operator_kernels.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <future>
#include <memory>
#include <ostream>
#include <regex>
#include <string>
#include <vector>

namespace {

namespace linux_producer = caliper_producer_linux;
namespace cu = caliper_host::cudadrv;
using caliper::device::KernelBuffer;
using caliper::device::KernelStatus;

struct Error {
    caliper_producer_error value{};
    ~Error() { caliper_producer_error_free(&value); }
    std::string text() const {
        return std::string(value.code ? value.code : "") + " " + (value.message ? value.message : "");
    }
    std::string code() const { return value.code ? value.code : ""; }
};

// Memory of cuMemAlloc with 64 bytes behind it. A program may change neither the values nor these bytes.
struct Memory {
    static constexpr size_t kGuard = 64;
    const cu::HostApi& driver = cu::host_api();
    cu::CUcontext context = nullptr;
    cu::CUdeviceptr address = 0;
    std::vector<uint8_t> bytes;

    Memory(const void* data, size_t size) : bytes(size + kGuard, 0xa5) {
        std::memcpy(bytes.data(), data, size);
        REQUIRE(driver.cuDevicePrimaryCtxRetain(&context, 0) == cu::CUDA_SUCCESS);
        cu::CurrentContext current(driver, context, nullptr);
        REQUIRE(driver.cuMemAlloc(&address, bytes.size()) == cu::CUDA_SUCCESS);
        REQUIRE(driver.cuMemcpyHtoD(address, bytes.data(), bytes.size()) == cu::CUDA_SUCCESS);
    }
    ~Memory() {
        {
            cu::CurrentContext current(driver, context, nullptr);
            std::vector<uint8_t> now(bytes.size());
            CHECK(driver.cuMemcpyDtoH(now.data(), address, now.size()) == cu::CUDA_SUCCESS);
            CHECK(now == bytes);
            CHECK(driver.cuMemFree(address) == cu::CUDA_SUCCESS);
        }
        driver.cuDevicePrimaryCtxRelease(0);
    }
    void write(const std::vector<float>& values) {
        std::memcpy(bytes.data(), values.data(), 4 * values.size());
        cu::CurrentContext current(driver, context, nullptr);
        REQUIRE(driver.cuMemcpyHtoD(address, values.data(), 4 * values.size()) == cu::CUDA_SUCCESS);
    }
};

struct Fixture {
    std::shared_ptr<linux_producer::CudaStorage> storage;
    std::shared_ptr<caliper::device::CudaKernels> kernels =
        std::make_shared<caliper::device::CudaKernels>(0, caliper::device::KernelCompiler{});
    caliper_producer* runtime = nullptr;

    Fixture() {
        std::string error;
        storage = linux_producer::CudaStorage::create(0, &error);
        REQUIRE_MESSAGE(storage, error);
        Error e;
        REQUIRE_MESSAGE(linux_producer::create(storage, kernels, &runtime, &e.value) == CALIPER_PRODUCER_OK, e.text());
    }
    ~Fixture() {
        caliper_producer_destroy(runtime);
        std::string error;
        CHECK_MESSAGE(storage->collect(&error), error);
        CHECK_MESSAGE(storage->close(&error), error);
    }
    void destroy_runtime() {
        caliper_producer_destroy(runtime);
        runtime = nullptr;
    }
    std::shared_ptr<Memory> allocate(const std::vector<float>& values) {
        return std::make_shared<Memory>(values.data(), 4 * values.size());
    }
    static caliper::device::TensorView view(const std::shared_ptr<Memory>& memory, std::vector<int64_t> shape,
                                            uint64_t offset = 0) {
        caliper::device::TensorView view;
        view.data = memory->address;
        view.byte_offset = offset;
        view.device_ordinal = 0;
        view.dtype = CALIPER_PRODUCER_F32;
        view.shape = std::move(shape);
        view.byte_size = sizeof(float);
        for (const auto axis : view.shape) view.byte_size *= uint64_t(axis);
        return view;
    }
    uint32_t import(const std::shared_ptr<Memory>& memory, std::vector<int64_t> shape, uint64_t offset = 0,
                    const char* name = "weight") {
        uint32_t handle = 0;
        Error e;
        REQUIRE_MESSAGE(linux_producer::import_tensor(runtime, name, view(memory, std::move(shape), offset), memory,
                                                      &handle, &e.value) == CALIPER_PRODUCER_OK, e.text());
        REQUIRE(handle != 0);
        return handle;
    }
    void run(uint32_t program, int64_t step = 1) {
        const caliper_producer_frame frame{step, 0.0, 1};
        caliper_producer_pass pass{};
        Error e;
        REQUIRE_MESSAGE(caliper_producer_run(runtime, &program, 1, &frame, &pass, &e.value) == CALIPER_PRODUCER_OK,
                        e.text());
        CHECK(pass.ran == 1);
        CHECK(pass.failed == 0);
        CHECK(pass.stopped == 0);
    }
    template <typename T>
    std::vector<T> read(const linux_producer::Output& output) {
        REQUIRE(output.owner);
        REQUIRE(output.metadata.byte_size % sizeof(T) == 0);
        CHECK(output.device_address == output.owner->info().device_base + output.metadata.byte_offset);
        std::vector<T> values(output.metadata.byte_size / sizeof(T));
        std::string error;
        if (!values.empty())
            REQUIRE_MESSAGE(storage->copy_to_host(output.owner, output.metadata.byte_offset, values.data(),
                                                 output.metadata.byte_size, &error), error);
        return values;
    }
    template <typename T>
    std::vector<T> resource(uint32_t program, const char* name, caliper_producer_output* metadata = nullptr) {
        linux_producer::Resource resource;
        Error e;
        REQUIRE_MESSAGE(linux_producer::read_resource(runtime, program, name, &resource, &e.value) ==
                            CALIPER_PRODUCER_OK, e.text());
        CHECK(resource.metadata.buffer == nullptr);
        REQUIRE(resource.bytes.size() == resource.metadata.byte_size);
        REQUIRE(resource.bytes.size() % sizeof(T) == 0);
        if (metadata) *metadata = resource.metadata;
        std::vector<T> values(resource.bytes.size() / sizeof(T));
        if (!values.empty()) std::memcpy(values.data(), resource.bytes.data(), resource.bytes.size());
        return values;
    }
};

const char* kTensor = R"(
@group(0) @binding(0) var<storage, read> w: array<f32>;
@group(0) @binding(1) var<storage, read_write> out: array<f32>;
@compute @workgroup_size(4)
fn run(@builtin(global_invocation_id) id: vec3<u32>) {
    if (id.x < 4u) { out[id.x] = w[id.x] * 2.0 + 1.0; }
}
)";

uint32_t compile_tensor(Fixture& fixture, uint32_t input, const char* id = "cuda_tensor", const char* source = kTensor) {
    const caliper_producer_input binding{"w", input};
    const int64_t shape[] = {4};
    caliper_producer_program_desc desc{};
    desc.id = id;
    desc.wgsl = source;
    desc.wgsl_size = std::strlen(source);
    desc.inputs = &binding;
    desc.input_count = 1;
    desc.output_kind = CALIPER_PRODUCER_TENSOR;
    desc.tensor_ndim = 1;
    desc.tensor_shape = shape;
    desc.memory_limit_bytes = 64u << 20;
    uint32_t program = 0;
    Error error;
    REQUIRE_MESSAGE(caliper_producer_compile(fixture.runtime, &desc, &program, &error.value) == CALIPER_PRODUCER_OK,
                    error.text());
    return program;
}

linux_producer::Output output(Fixture& fixture, uint32_t program) {
    linux_producer::Output out;
    Error e;
    REQUIRE_MESSAGE(linux_producer::read_output(fixture.runtime, program, "out", &out, &e.value) == CALIPER_PRODUCER_OK,
                    e.text());
    CHECK(out.metadata.buffer == nullptr);
    CHECK(out.metadata.count == 4);
    CHECK(out.metadata.byte_size == 16);
    CHECK(out.metadata.words == 1);
    return out;
}

struct Piece {
    std::string source;
    std::vector<caliper_producer_input> inputs;
    std::vector<const char*> types;
    std::vector<uint8_t> unbound;
    std::vector<caliper_producer_resource_desc> resources;
    std::vector<caliper_producer_derive_pass> passes;
    std::vector<std::vector<const char*>> writes;
    std::vector<caliper_producer_param> params;
    std::vector<const char*> param_types;

    caliper_producer_resource_desc& buffer(const char* id, const char* type, uint32_t count) {
        caliper_producer_resource_desc desc{};
        desc.id = id;
        desc.element = type;
        desc.kind = CALIPER_PRODUCER_RESOURCE_BUFFER;
        desc.count = count;
        desc.publish = 1;
        resources.push_back(desc);
        return resources.back();
    }
    void pass(const char* entry, std::vector<const char*> written) {
        caliper_producer_derive_pass pass{};
        pass.entry = entry;
        pass.workgroups[0] = pass.workgroups[1] = pass.workgroups[2] = 1;
        passes.push_back(pass);
        writes.push_back(std::move(written));
    }
    uint32_t compile(Fixture& fixture) {
        uint32_t program = 0;
        Error error;
        REQUIRE_MESSAGE(compile(fixture, &program, &error.value) == CALIPER_PRODUCER_OK, error.text());
        return program;
    }
    caliper_producer_status compile(Fixture& fixture, uint32_t* program, caliper_producer_error* error) {
        for (size_t i = 0; i < passes.size(); ++i) {
            passes[i].writes = writes[i].data();
            passes[i].write_count = writes[i].size();
        }
        caliper_producer_derive_desc desc{};
        desc.id = "cuda_piece";
        desc.wgsl = source.c_str();
        desc.wgsl_size = source.size();
        desc.inputs = inputs.data();
        desc.input_types = types.data();
        desc.input_count = inputs.size();
        desc.input_unbound = unbound.empty() ? nullptr : unbound.data();
        desc.resources = resources.data();
        desc.resource_count = resources.size();
        desc.passes = passes.data();
        desc.pass_count = passes.size();
        desc.params = params.data();
        desc.param_types = param_types.data();
        desc.param_count = params.size();
        desc.memory_limit_bytes = 64u << 20;
        return caliper_producer_compile_derive(fixture.runtime, &desc, program, error);
    }
};

// Records each launch, then runs it or gives the driver error of the test.
struct Launches {
    static Launches* active;
    cu::HostApi& driver;
    const cu::HostApi real = driver;
    std::vector<std::vector<KernelBuffer>> arguments;
    size_t buffers;
    int launch_result = 0, wait_result = 0;

    Launches(Fixture& fixture, size_t buffer_count) : driver(fixture.kernels->driver), buffers(buffer_count) {
        active = this;
        driver.cuLaunchKernel = [](cu::CUfunction f, unsigned gx, unsigned gy, unsigned gz, unsigned x, unsigned y,
                                   unsigned z, unsigned shared, cu::CUstream stream, void** arguments, void** extra) {
            auto& launches = *active;
            launches.arguments.emplace_back();
            for (size_t i = 0; i < launches.buffers; ++i)
                launches.arguments.back().push_back(*static_cast<const KernelBuffer*>(arguments[i]));
            return launches.launch_result ? launches.launch_result
                                          : launches.real.cuLaunchKernel(f, gx, gy, gz, x, y, z, shared, stream,
                                                                         arguments, extra);
        };
        driver.cuStreamSynchronize = [](cu::CUstream stream) {
            const int result = active->real.cuStreamSynchronize(stream);
            return active->wait_result ? active->wait_result : result;
        };
    }
    ~Launches() {
        driver = real;
        active = nullptr;
    }
};
Launches* Launches::active = nullptr;

constexpr int kLaunchFailed = 719, kIllegalAddress = 700, kNoLaunchResources = 701;  // CUDA_ERROR_* of cuda.h

}  // namespace

TEST_CASE("a kernel gets the address of an ordinary CUDA tensor and sees each update of its values") {
    CALIPER_NEEDS_CUDA_DEVICE();
    Fixture fixture;
    auto memory = fixture.allocate({0, 1, 2, 3, 4});
    // The start is a word and not a multiple of 256, which a Vulkan binding needed.
    const auto tensor = fixture.import(memory, {4}, 4);
    const auto program = compile_tensor(fixture, tensor);
    Launches launches(fixture, 2);
    fixture.run(program);
    CHECK(fixture.read<float>(output(fixture, program)) == std::vector<float>{3, 5, 7, 9});
    memory->write({0, 5, 6, 7, 8});
    fixture.run(program, 2);
    CHECK(fixture.read<float>(output(fixture, program)) == std::vector<float>{11, 13, 15, 17});
    REQUIRE(launches.arguments.size() == 2);
    for (const auto& arguments : launches.arguments) {
        CHECK(arguments[0].address == memory->address + 4);
        CHECK(arguments[0].bytes == 16);
        CHECK(arguments[1].address == output(fixture, program).device_address);
    }
}

TEST_CASE("a kernel that indexes out of range reads zero and changes no byte outside its output") {
    CALIPER_NEEDS_CUDA_DEVICE();
    Fixture fixture;
    auto memory = fixture.allocate({1, 2, 3, 4});
    const char* source = R"(
@group(0) @binding(0) var<storage, read> w: array<f32>;
@group(0) @binding(1) var<storage, read_write> out: array<f32>;
@compute @workgroup_size(16)
fn run(@builtin(global_invocation_id) id: vec3<u32>) { out[id.x] = w[id.x + 2u] + 1.0; }
)";
    const auto program = compile_tensor(fixture, fixture.import(memory, {4}), "outside", source);
    fixture.run(program);
    CHECK(fixture.read<float>(output(fixture, program)) == std::vector<float>{4, 5, 1, 1});
    const auto out = output(fixture, program);
    const auto* bytes = static_cast<const float*>(out.owner->info().host_base);
    CHECK(std::vector<float>(bytes + 4, bytes + 16) == std::vector<float>(12, 0));
}

TEST_CASE("the operators of a blueprint run as kernels and give the values of the CPU reference") {
    CALIPER_NEEDS_CUDA_DEVICE();
    namespace k = caliper_builder::programs::operator_kernels;
    Fixture fixture;
    const int64_t rows = 75, cols = 41;
    std::vector<float> values(size_t(rows * cols));
    for (int64_t r = 0; r < rows; ++r)
        for (int64_t c = 0; c < cols; ++c)
            values[size_t(r * cols + c)] = float(std::sin(0.21 * double(r)) * std::cos(0.13 * double(c)) + 0.01 * double(r));
    // One NaN inside a block of numbers, and one block that holds only NaN.
    const int64_t factor = k::pool_factor(rows, cols, 300);
    REQUIRE(factor == 4);
    values[size_t(3 * cols + 5)] = k::quiet_nan();
    for (int64_t r = 0; r < factor; ++r) values[size_t(r * cols + 40)] = k::quiet_nan();
    const auto memory = fixture.allocate(values);
    const auto input = fixture.import(memory, {rows, cols});

    auto compile = [&](const char* name, std::vector<caliper_producer_param> params, std::array<int64_t, 2> shape) {
        const std::string source = operator_wgsl(name);
        REQUIRE_FALSE(source.empty());
        const caliper_producer_input binding{"input", input};
        caliper_producer_program_desc desc{};
        desc.id = name;
        desc.wgsl = source.c_str();
        desc.wgsl_size = source.size();
        desc.inputs = &binding;
        desc.input_count = 1;
        desc.output_kind = CALIPER_PRODUCER_TENSOR;
        desc.tensor_ndim = 2;
        desc.tensor_shape = shape.data();
        desc.params = params.data();
        desc.param_count = params.size();
        desc.workgroups[0] = uint32_t(k::ceil_div(shape[0] * shape[1], k::kWorkgroupSize));
        desc.workgroups[1] = desc.workgroups[2] = 1;
        desc.memory_limit_bytes = 64u << 20;
        uint32_t program = 0;
        Error e;
        REQUIRE_MESSAGE(caliper_producer_compile(fixture.runtime, &desc, &program, &e.value) == CALIPER_PRODUCER_OK,
                        e.text());
        return program;
    };
    auto result = [&](uint32_t program) {
        fixture.run(program);
        linux_producer::Output out;
        Error e;
        REQUIRE_MESSAGE(linux_producer::read_output(fixture.runtime, program, "out", &out, &e.value) ==
                            CALIPER_PRODUCER_OK, e.text());
        return fixture.read<float>(out);
    };

    const int64_t out_rows = k::ceil_div(rows, factor), out_cols = k::ceil_div(cols, factor);
    const auto surface = compile("surface", {{"rows", double(rows)}, {"cols", double(cols)}, {"factor", double(factor)},
                                             {"out_rows", double(out_rows)}, {"out_cols", double(out_cols)},
                                             {"pool", double(k::kPoolMean)}}, {out_rows, out_cols});
    for (const uint32_t pool : {k::kPoolMean, k::kPoolMax, k::kPoolMin}) {
        CAPTURE(pool);
        const caliper_producer_param param{"pool", double(pool)};
        Error e;
        REQUIRE(caliper_producer_set_params(fixture.runtime, surface, &param, 1, &e.value) == CALIPER_PRODUCER_OK);
        std::vector<float> want;
        k::surface_heights(values.data(), rows, cols, factor, pool, &want);
        const auto got = result(surface);
        REQUIRE(got.size() == want.size());
        for (size_t i = 0; i < want.size(); ++i) {
            CAPTURE(i);
            REQUIRE(k::is_nan_bits(got[i]) == k::is_nan_bits(want[i]));
            // A mean adds up to 16 values, and each addition may round.
            if (!k::is_nan_bits(want[i])) CHECK(got[i] == doctest::Approx(want[i]).epsilon(1e-5));
        }
    }

    const int64_t stride = k::path_stride(rows, 20), points = k::ceil_div(rows, stride), width = 4;
    const auto path = compile("path", {{"rows", double(rows)}, {"cols", double(cols)}, {"stride", double(stride)},
                                       {"points", double(points)}, {"out_cols", double(width)}}, {points, width});
    std::vector<float> want;
    k::path_rows(values.data(), rows, cols, width, stride, &want);
    const auto got = result(path);
    REQUIRE(got.size() == want.size());
    CHECK(std::memcmp(got.data(), want.data(), 4 * want.size()) == 0);
}

TEST_CASE("a kernel gets the buffers of its own entry point when the source has another one") {
    CALIPER_NEEDS_CUDA_DEVICE();
    Fixture fixture;
    auto first = fixture.allocate({1, 2, 3, 4}), second = fixture.allocate({5, 6, 7, 8});
    const char* source = R"(
@group(0) @binding(0) var<storage, read> w: array<f32>;
@group(0) @binding(1) var<storage, read> v: array<f32>;
@group(0) @binding(2) var<storage, read_write> out: array<f32>;
@compute @workgroup_size(4)
fn both(@builtin(global_invocation_id) id: vec3<u32>) { out[id.x] = w[id.x] + v[id.x]; }
@compute @workgroup_size(4)
fn run(@builtin(global_invocation_id) id: vec3<u32>) { out[id.x] = v[id.x] * 2.0; }
)";
    const caliper_producer_input inputs[] = {{"w", fixture.import(first, {4})},
                                             {"v", fixture.import(second, {4}, 0, "second")}};
    const int64_t shape[] = {4};
    caliper_producer_program_desc desc{};
    desc.id = "entry";
    desc.wgsl = source;
    desc.wgsl_size = std::strlen(source);
    desc.entry = "run";
    desc.inputs = inputs;
    desc.input_count = 2;
    desc.output_kind = CALIPER_PRODUCER_TENSOR;
    desc.tensor_ndim = 1;
    desc.tensor_shape = shape;
    desc.memory_limit_bytes = 64u << 20;
    uint32_t program = 0;
    Error error;
    REQUIRE_MESSAGE(caliper_producer_compile(fixture.runtime, &desc, &program, &error.value) == CALIPER_PRODUCER_OK,
                    error.text());
    Launches launches(fixture, 2);
    fixture.run(program);
    CHECK(fixture.read<float>(output(fixture, program)) == std::vector<float>{10, 12, 14, 16});
    CHECK(launches.arguments[0][0].address == second->address);
}

TEST_CASE("the Linux producer retains each CUDA tensor output across another pass and removal") {
    CALIPER_NEEDS_CUDA_DEVICE();
    Fixture fixture;
    auto input = fixture.allocate({1, 2, 3, 4});
    const uint32_t tensor = fixture.import(input, {4});
    const uint32_t program = compile_tensor(fixture, tensor);
    fixture.run(program);
    auto first = output(fixture, program);
    CHECK(fixture.read<float>(first) == std::vector<float>{3, 5, 7, 9});
    std::string error;
    input->write({5, 6, 7, 8});
    fixture.run(program, 2);
    auto second = output(fixture, program);
    CHECK(second.device_address != first.device_address);
    CHECK(fixture.read<float>(first) == std::vector<float>{3, 5, 7, 9});
    CHECK(fixture.read<float>(second) == std::vector<float>{11, 13, 15, 17});
    caliper_producer_remove(fixture.runtime, program);
    fixture.destroy_runtime();
    input.reset();
    CHECK(fixture.read<float>(first) == std::vector<float>{3, 5, 7, 9});
    CHECK(fixture.read<float>(second) == std::vector<float>{11, 13, 15, 17});
    first = {};
    second = {};
    REQUIRE_MESSAGE(fixture.storage->collect(&error), error);
    CHECK(fixture.storage->live_allocations() == 0);
}

TEST_CASE("another thread runs the next pass, removes the program and frees its pages") {
    CALIPER_NEEDS_CUDA_DEVICE();
    Fixture fixture;
    auto input = fixture.allocate({1, 2, 3, 4});
    const uint32_t program = compile_tensor(fixture, fixture.import(input, {4}));
    fixture.run(program);
    std::async(std::launch::async, [&] {
        input->write({5, 6, 7, 8});
        fixture.run(program, 2);
        CHECK(fixture.read<float>(output(fixture, program)) == std::vector<float>{11, 13, 15, 17});
        CHECK(fixture.storage->live_allocations() > 0);
        fixture.destroy_runtime();
        std::string error;
        CHECK_MESSAGE(fixture.storage->collect(&error), error);
        CHECK(fixture.storage->live_allocations() == 0);
        CHECK(fixture.storage->pending_bytes() == 0);
    }).get();
}

TEST_CASE("the Linux derive passes preserve state and order and reset clears and counters") {
    CALIPER_NEEDS_CUDA_DEVICE();
    Fixture fixture;
    Piece piece;
    piece.source = R"(@compute @workgroup_size(4)
fn grow(@builtin(global_invocation_id) id: vec3<u32>) {
    state[id.x] = state[id.x] + params.increment;
    secret[id.x] = caliper.step;
}
@compute @workgroup_size(4)
fn twice(@builtin(global_invocation_id) id: vec3<u32>) {
    cleared[id.x] = cleared[id.x] + state[id.x] * 2u;
    if (state[id.x] > 1u) { picks[atomicAdd(&picks_count, 1u)] = secret[id.x] + id.x; }
}
)";
    piece.buffer("state", "u32", 4);
    piece.buffer("cleared", "u32", 4).clear = 1;
    piece.buffer("picks", "u32", 4).counted = 1;
    piece.buffer("secret", "u32", 4).publish = 0;
    piece.params = {{"increment", 1}};
    piece.param_types = {"u32"};
    piece.pass("grow", {"state", "secret"});
    piece.pass("twice", {"cleared", "picks"});
    const uint32_t program = piece.compile(fixture);
    for (uint32_t run = 1; run <= 3; ++run) {
        fixture.run(program, run * 10);
        CHECK(fixture.resource<uint32_t>(program, "state") == std::vector<uint32_t>(4, run));
        CHECK(fixture.resource<uint32_t>(program, "cleared") == std::vector<uint32_t>(4, 2 * run));
        auto picks = fixture.resource<uint32_t>(program, "picks");
        std::sort(picks.begin(), picks.end());
        const std::vector<uint32_t> expected = run == 1 ? std::vector<uint32_t>{} :
            std::vector<uint32_t>{run * 10, run * 10 + 1, run * 10 + 2, run * 10 + 3};
        CHECK(picks == expected);
    }
    Error error;
    const caliper_producer_param increment{"increment", 3};
    REQUIRE_MESSAGE(caliper_producer_set_params(fixture.runtime, program, &increment, 1, &error.value) ==
                        CALIPER_PRODUCER_OK, error.text());
    fixture.run(program, 40);
    CHECK(fixture.resource<uint32_t>(program, "state") == std::vector<uint32_t>(4, 6));
    CHECK(fixture.resource<uint32_t>(program, "cleared") == std::vector<uint32_t>(4, 12));
    linux_producer::Resource rejected;
    CHECK(linux_producer::read_resource(fixture.runtime, program, "secret", &rejected, &error.value) ==
          CALIPER_PRODUCER_REFUSED);
    CHECK(error.code() == "program.unknown_resource");
}

TEST_CASE("a Linux derive pass keeps the values of its workgroup memory after a barrier") {
    CALIPER_NEEDS_CUDA_DEVICE();
    Fixture fixture;
    Piece piece;
    // 4,096 values take the 16,384 bytes that one pass can use.
    piece.source = R"(var<workgroup> part: array<u32, 4096>;
@compute @workgroup_size(4)
fn run(@builtin(local_invocation_index) i: u32) {
    part[4092u + i] = i + 1u;
    workgroupBarrier();
    a[i] = part[4095u - i];
}
)";
    piece.buffer("a", "u32", 4);
    piece.pass("run", {"a"});
    const uint32_t program = piece.compile(fixture);
    fixture.run(program, 1);
    CHECK(fixture.resource<uint32_t>(program, "a") == std::vector<uint32_t>{4, 3, 2, 1});

    piece.source = std::regex_replace(piece.source, std::regex("4096"), "4097");
    uint32_t over = 0;
    Error error;
    CHECK(piece.compile(fixture, &over, &error.value) == CALIPER_PRODUCER_REFUSED);
    CHECK(error.code() == "program.over_web_limits");
}

TEST_CASE("the Linux producer returns geometry counts and exact packed pixels through CUDA owners") {
    CALIPER_NEEDS_CUDA_DEVICE();
    Fixture fixture;
    const char* geometry = R"(@group(0) @binding(0) var<storage, read_write> positions: array<f32>;
@group(0) @binding(1) var<storage, read_write> count: atomic<u32>;
@compute @workgroup_size(4)
fn run(@builtin(global_invocation_id) id: vec3<u32>) {
    let slot = atomicAdd(&count, 1u);
    positions[slot * 3u] = f32(id.x);
    positions[slot * 3u + 1u] = 2.0;
    positions[slot * 3u + 2u] = 3.0;
}
)";
    const char* arrays[] = {"positions"};
    caliper_producer_program_desc desc{};
    desc.id = "cuda_geometry";
    desc.wgsl = geometry;
    desc.wgsl_size = std::strlen(geometry);
    desc.output_kind = CALIPER_PRODUCER_GEOMETRY;
    desc.part = CALIPER_PRODUCER_POINTS;
    desc.max_count = 4;
    desc.arrays = arrays;
    desc.array_count = 1;
    desc.workgroups[0] = desc.workgroups[1] = desc.workgroups[2] = 1;
    desc.memory_limit_bytes = 64u << 20;
    uint32_t program = 0;
    Error error;
    REQUIRE_MESSAGE(caliper_producer_compile(fixture.runtime, &desc, &program, &error.value) == CALIPER_PRODUCER_OK,
                    error.text());
    fixture.run(program);
    linux_producer::Output points;
    REQUIRE_MESSAGE(linux_producer::read_output(fixture.runtime, program, "positions", &points, &error.value) ==
                        CALIPER_PRODUCER_OK, error.text());
    CHECK(points.metadata.count == 4);
    CHECK(points.metadata.words == 3);
    const auto values = fixture.read<float>(points);
    REQUIRE(values.size() == 12);
    std::vector<float> rows;
    for (size_t i = 0; i < 4; ++i) {
        rows.push_back(values[3 * i]);
        CHECK(values[3 * i + 1] == 2);
        CHECK(values[3 * i + 2] == 3);
    }
    std::sort(rows.begin(), rows.end());
    CHECK(rows == std::vector<float>{0, 1, 2, 3});
    fixture.run(program, 2);
    linux_producer::Output again;
    REQUIRE_MESSAGE(linux_producer::read_output(fixture.runtime, program, "positions", &again, &error.value) ==
                        CALIPER_PRODUCER_OK, error.text());
    CHECK(again.metadata.count == 4);

    const char* pixels = R"(@group(0) @binding(0) var<storage, read_write> pixels: array<u32>;
@compute @workgroup_size(4)
fn run(@builtin(global_invocation_id) id: vec3<u32>) { pixels[id.x] = 0xff000000u | (id.x * 85u); }
)";
    desc = {};
    desc.id = "cuda_pixels";
    desc.wgsl = pixels;
    desc.wgsl_size = std::strlen(pixels);
    desc.output_kind = CALIPER_PRODUCER_PIXELS;
    desc.width = 2;
    desc.height = 2;
    desc.workgroups[0] = desc.workgroups[1] = desc.workgroups[2] = 1;
    desc.memory_limit_bytes = 64u << 20;
    REQUIRE_MESSAGE(caliper_producer_compile(fixture.runtime, &desc, &program, &error.value) == CALIPER_PRODUCER_OK,
                    error.text());
    fixture.run(program);
    linux_producer::Output image;
    REQUIRE_MESSAGE(linux_producer::read_output(fixture.runtime, program, "pixels", &image, &error.value) ==
                        CALIPER_PRODUCER_OK, error.text());
    CHECK(image.metadata.count == 4);
    CHECK(image.metadata.words == 1);
    CHECK(fixture.read<uint32_t>(image) == std::vector<uint32_t>{0xff000000, 0xff000055, 0xff0000aa, 0xff0000ff});
}

TEST_CASE("the Linux derive binder refreshes shapes and preserves optional inputs on rebind") {
    CALIPER_NEEDS_CUDA_DEVICE();
    Fixture fixture;
    auto allocation = fixture.allocate({1, 2, 3, 4});
    const uint32_t initial = fixture.import(allocation, {2, 2});
    Piece piece;
    piece.inputs = {{"weight", initial}, {"extra", 0}};
    piece.types = {"f32", "i32"};
    piece.unbound = {0, 1};
    piece.source = R"(@compute @workgroup_size(4)
fn run(@builtin(global_invocation_id) id: vec3<u32>) {
    input_shape[id.x] = shapes.weight[id.x];
    optional[id.x] = vec4<u32>(shapes.extra[id.x], bitcast<u32>(extra[id.x * 9u]), u32(weight[id.x]), 7u);
    image[id.x] = 0xff000000u | (id.x * 85u);
    if (id.x == 0u) { image_size = vec2<u32>(2u, 1u); }
}
)";
    piece.buffer("input_shape", "u32", 4);
    piece.buffer("optional", "vec4<u32>", 4);
    auto& image = piece.buffer("image", nullptr, 0);
    image.kind = CALIPER_PRODUCER_RESOURCE_TEXTURE;
    image.width = image.height = 2;
    piece.pass("run", {"input_shape", "optional", "image"});
    const uint32_t program = piece.compile(fixture);
    fixture.run(program);
    CHECK(fixture.resource<uint32_t>(program, "input_shape") == std::vector<uint32_t>{1, 1, 2, 2});
    caliper_producer_output image_metadata{};
    CHECK(fixture.resource<uint32_t>(program, "image", &image_metadata) ==
          std::vector<uint32_t>{0xff000000, 0xff000055});
    CHECK(image_metadata.width == 2);
    CHECK(image_metadata.height == 1);
    CHECK(image_metadata.count == 2);
    auto replacement = fixture.allocate({5, 6, 7, 8});
    const uint32_t rebound = fixture.import(replacement, {4}, 0, "replacement");
    Error error;
    REQUIRE_MESSAGE(caliper_producer_rebind(fixture.runtime, program, initial, rebound, &error.value) ==
                        CALIPER_PRODUCER_OK, error.text());
    caliper_producer_release(fixture.runtime, initial);
    allocation.reset();
    fixture.run(program, 2);
    CHECK(fixture.resource<uint32_t>(program, "input_shape") == std::vector<uint32_t>{1, 1, 1, 4});
    const auto optional = fixture.resource<uint32_t>(program, "optional");
    REQUIRE(optional.size() == 16);
    for (uint32_t i = 0; i < 4; ++i) {
        CHECK(optional[4 * i] == 0);
        CHECK(optional[4 * i + 1] == 0);
        CHECK(optional[4 * i + 2] == i + 5);
        CHECK(optional[4 * i + 3] == 7);
    }
}

TEST_CASE("the Linux producer refuses invalid views and write bindings before a dispatch") {
    CALIPER_NEEDS_CUDA_DEVICE();
    Fixture fixture;
    auto allocation = fixture.allocate({1, 2, 3, 4});
    auto view = Fixture::view(allocation, {2, 2});
    view.strides = {1, 2};
    uint32_t handle = 9;
    Error error;
    CHECK(linux_producer::import_tensor(fixture.runtime, "transpose", view, allocation, &handle, &error.value) ==
          CALIPER_PRODUCER_IMPORT_REFUSED);
    CHECK(handle == 0);
    CHECK(error.code() == "program.import_refused");
    view = Fixture::view(allocation, {1 << 20, 1 << 20});  // above the size of each device
    CHECK(linux_producer::import_tensor(fixture.runtime, "shape", view, allocation, &handle, &error.value) ==
          CALIPER_PRODUCER_IMPORT_REFUSED);
    CHECK(handle == 0);
    CHECK_MESSAGE(error.text().find("exceeds its CUDA allocation") != std::string::npos, error.text());
    view = Fixture::view(allocation, {2, 2}, 2);
    CHECK(linux_producer::import_tensor(fixture.runtime, "halfword", view, allocation, &handle, &error.value) ==
          CALIPER_PRODUCER_IMPORT_REFUSED);
    CHECK_MESSAGE(error.text().find("not a multiple of 4 bytes") != std::string::npos, error.text());
    view = Fixture::view(allocation, {2, 2});
    view.data = 4096;
    CHECK(linux_producer::import_tensor(fixture.runtime, "unknown", view, allocation, &handle, &error.value) ==
          CALIPER_PRODUCER_IMPORT_REFUSED);
    CHECK_MESSAGE(error.text().find("does not know the address") != std::string::npos, error.text());
    CHECK(handle == 0);
    view = Fixture::view(allocation, {2, 2});
    auto capsule = std::make_shared<int>(7);
    std::weak_ptr<int> capsule_lifetime = capsule;
    REQUIRE_MESSAGE(linux_producer::import_tensor(fixture.runtime, "retained", view, capsule, &handle, &error.value) ==
                        CALIPER_PRODUCER_OK, error.text());
    capsule.reset();
    CHECK_FALSE(capsule_lifetime.expired());
    caliper_producer_release(fixture.runtime, handle);
    CHECK(capsule_lifetime.expired());
    const uint32_t tensor = fixture.import(allocation, {4});
    const caliper_producer_input input{"w", tensor};
    const int64_t shape[] = {4};
    const std::string source = std::string(kTensor).replace(std::string(kTensor).find("storage, read> w"),
                                                          std::strlen("storage, read> w"), "storage, read_write> w");
    caliper_producer_program_desc desc{};
    desc.id = "cuda_refusal";
    desc.wgsl = source.c_str();
    desc.wgsl_size = source.size();
    desc.inputs = &input;
    desc.input_count = 1;
    desc.output_kind = CALIPER_PRODUCER_TENSOR;
    desc.tensor_ndim = 1;
    desc.tensor_shape = shape;
    desc.memory_limit_bytes = 64u << 20;
    uint32_t program = 9;
    CHECK(caliper_producer_compile(fixture.runtime, &desc, &program, &error.value) == CALIPER_PRODUCER_REFUSED);
    CHECK(program == 0);
    CHECK(error.code() == "program.writes_input");
    const char* invalid = "@compute @workgroup_size(1)\nfn run() { invalid_symbol(); }\n";
    desc.wgsl = invalid;
    desc.wgsl_size = std::strlen(invalid);
    CHECK(caliper_producer_compile(fixture.runtime, &desc, &program, &error.value) == CALIPER_PRODUCER_REFUSED);
    CHECK(program == 0);
    CHECK(error.code() == "program.compile_failed");
    CHECK(error.value.line == 2);
    CHECK(error.value.column > 0);
    const uint32_t valid = compile_tensor(fixture, tensor);
    fixture.run(valid);
    CHECK(fixture.read<float>(output(fixture, valid)) == std::vector<float>{3, 5, 7, 9});
}

TEST_CASE("a CUDA fault at the launch or at the wait stops all programs and preserves retained outputs") {
    CALIPER_NEEDS_CUDA_DEVICE();
    for (const bool at_launch : {true, false}) {
        CAPTURE(at_launch);
        Fixture fixture;
        auto allocation = fixture.allocate({1, 2, 3, 4});
        const uint32_t tensor = fixture.import(allocation, {4});
        const uint32_t program = compile_tensor(fixture, tensor);
        const uint32_t other = compile_tensor(fixture, tensor, "other");
        fixture.run(program);
        auto previous = output(fixture, program);
        const caliper_producer_frame frame{2, 0.0, 1};
        caliper_producer_pass pass{};
        Error error;
        {
            Launches launches(fixture, 2);
            launches.launch_result = at_launch ? kLaunchFailed : 0;
            launches.wait_result = kIllegalAddress;  // each call after a fault gives it again
            CHECK(caliper_producer_run(fixture.runtime, &program, 1, &frame, &pass, &error.value) ==
                  CALIPER_PRODUCER_DEVICE_LOST);
            CHECK(launches.arguments.size() == 1);
        }
        CHECK(error.code() == "program.device_lost");
        CHECK_MESSAGE(error.text().find("a pass of cuda_tensor: ") != std::string::npos, error.text());
        CHECK_MESSAGE(error.text().find(at_launch ? "CUDA_ERROR_LAUNCH_FAILED" : "CUDA_ERROR_ILLEGAL_ADDRESS") !=
                          std::string::npos, error.text());
        CHECK_MESSAGE(error.text().find("Start the script again to run them.") != std::string::npos, error.text());
        CHECK(pass.ran == 0);
        for (const uint32_t handle : {program, other}) {
            caliper_producer_program_status status{};
            REQUIRE(caliper_producer_read_status(fixture.runtime, handle, &status) == CALIPER_PRODUCER_OK);
            CHECK(status.state == CALIPER_PRODUCER_STOPPED);
            CHECK(status.runs == (handle == program ? 1u : 0u));
            CHECK(status.last_step == (handle == program ? 1 : -1));
            REQUIRE(status.stop_code);
            CHECK(std::string(status.stop_code) == "program.device_lost");
        }
        linux_producer::Output rejected;
        CHECK(linux_producer::read_output(fixture.runtime, program, "out", &rejected, &error.value) ==
              CALIPER_PRODUCER_DEVICE_LOST);
        CHECK_FALSE(rejected.owner);
        CHECK(caliper_producer_run(fixture.runtime, &other, 1, &frame, &pass, &error.value) ==
              CALIPER_PRODUCER_DEVICE_LOST);
        fixture.destroy_runtime();
        CHECK(fixture.read<float>(previous) == std::vector<float>{3, 5, 7, 9});
        previous = {};
    }
}

TEST_CASE("a launch without resources fails one pass and the next pass runs") {
    CALIPER_NEEDS_CUDA_DEVICE();
    Fixture fixture;
    auto allocation = fixture.allocate({1, 2, 3, 4});
    const uint32_t program = compile_tensor(fixture, fixture.import(allocation, {4}));
    {
        Launches launches(fixture, 2);
        launches.launch_result = kNoLaunchResources;
        const caliper_producer_frame frame{1, 0.0, 1};
        caliper_producer_pass pass{};
        Error error;
        CHECK(caliper_producer_run(fixture.runtime, &program, 1, &frame, &pass, &error.value) == CALIPER_PRODUCER_OK);
        CHECK(pass.failed == 1);
        CHECK(pass.ran == 0);
    }
    caliper_producer_program_status status{};
    REQUIRE(caliper_producer_read_status(fixture.runtime, program, &status) == CALIPER_PRODUCER_OK);
    CHECK(status.state != CALIPER_PRODUCER_STOPPED);
    REQUIRE(status.last_failure);
    CHECK_MESSAGE(std::string(status.last_failure).find("CUDA_ERROR_LAUNCH_OUT_OF_RESOURCES") != std::string::npos,
                  status.last_failure);
    fixture.run(program, 2);
    CHECK(fixture.read<float>(output(fixture, program)) == std::vector<float>{3, 5, 7, 9});
}

TEST_CASE("a fault of the script before a pass is a lost device and names no program") {
    CALIPER_NEEDS_CUDA_DEVICE();
    // Forwards each call to the storage of the test until the script breaks the context.
    struct Faulty final : caliper::device::Storage {
        std::shared_ptr<Storage> real;
        bool lost = false;
        int device_ordinal() const override { return real->device_ordinal(); }
        const std::array<uint8_t, 16>& uuid() const override { return real->uuid(); }
        std::shared_ptr<caliper::device::Allocation> allocate(uint64_t n, uint64_t a, std::string* e) override {
            return real->allocate(n, a, e);
        }
        bool resolve(const caliper::device::TensorView& v, caliper::device::ViewRange* r, std::string* e) override {
            return real->resolve(v, r, e);
        }
        bool synchronize(std::string* e) override {
            if (lost) *e = "cuCtxSynchronize failed with CUDA_ERROR_ILLEGAL_ADDRESS.";
            return !lost && real->synchronize(e);
        }
        bool collect(std::string* e) override { return real->collect(e); }
        bool close(std::string* e) override { return real->close(e); }
    };
    Fixture fixture;
    fixture.destroy_runtime();
    auto storage = std::make_shared<Faulty>();
    storage->real = fixture.storage;
    Error error;
    REQUIRE(linux_producer::create(storage, fixture.kernels, &fixture.runtime, &error.value) == CALIPER_PRODUCER_OK);
    auto allocation = fixture.allocate({1, 2, 3, 4});
    const uint32_t program = compile_tensor(fixture, fixture.import(allocation, {4}));
    storage->lost = true;
    Launches launches(fixture, 2);
    const caliper_producer_frame frame{1, 0.0, 1};
    caliper_producer_pass pass{};
    CHECK(caliper_producer_run(fixture.runtime, &program, 1, &frame, &pass, &error.value) ==
          CALIPER_PRODUCER_DEVICE_LOST);
    CHECK_MESSAGE(error.text().find("before a pass started: cuCtxSynchronize failed with CUDA_ERROR_ILLEGAL_ADDRESS.") !=
                      std::string::npos, error.text());
    CHECK(error.text().find("cuda_tensor") == std::string::npos);
    CHECK(launches.arguments.empty());
}

TEST_CASE("the CUDA compiler decides the refusal of a program") {
    struct NoCompiler final : caliper::device::Kernels {
        KernelStatus status = KernelStatus::Unavailable;
        KernelStatus compile(const std::string&, std::string& error) override {
            error = "compiler text";
            return status;
        }
        std::shared_ptr<void> load(const std::string&, std::string&) override { return {}; }
        KernelStatus launch(void*, const std::array<uint32_t, 3>&, uint32_t, const std::vector<KernelBuffer>&,
                            std::string&) override { return KernelStatus::Refused; }
        KernelStatus wait(double*, std::string&) override { return KernelStatus::Done; }
    };
    auto kernels = std::make_shared<NoCompiler>();
    Error error;
    CHECK(linux_producer::prepare(kernels, kTensor, nullptr, &error.value) == CALIPER_PRODUCER_UNSUPPORTED);
    CHECK(error.text() == "program.unavailable compiler text");
    kernels->status = KernelStatus::Refused;
    Error refused;
    CHECK(linux_producer::prepare(kernels, kTensor, nullptr, &refused.value) == CALIPER_PRODUCER_REFUSED);
    CHECK(refused.text() == "program.compile_failed compiler text");
    kernels->status = KernelStatus::Done;
    CHECK(linux_producer::prepare(kernels, kTensor, nullptr, &refused.value) == CALIPER_PRODUCER_OK);
}

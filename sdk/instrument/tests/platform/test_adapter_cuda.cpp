// Checks CUDA stream handoff and the lifetime of exportable tensor memory.
#include "../torch_fixture.h"
static bool cuda_ok() {
    return !caliper_test::force_no_gpu() && torch::cuda::is_available();
}
#define CALIPER_SKIP_NO_CUDA() CALIPER_SKIP_NO_GPU("no CUDA device")
#include <c10/cuda/CUDAGuard.h>
#include <c10/cuda/CUDAStream.h>
#include <memory>
#include <utility>
#include <vector>
TEST_CASE("stream_to_tensor: cuda tensor carries the producer stream when honored; drains when not") {
    if (!cuda_ok()) CALIPER_SKIP_NO_CUDA();
    torch::Tensor t = torch::ones({4, 4},
        torch::TensorOptions().device(torch::kCUDA)) * 2.0f;

    // On the DEFAULT current stream the handoff is honored but the handle it
    // carries is NULL — CUDAStream::stream() returns nullptr for the legacy
    // default stream by CUDA semantics (unlike MPS, whose queue pointer is
    // never NULL). That is still a correct, drain-elided handoff: the
    // renderer's NULL rung enqueues on the same legacy default stream the
    // producer used, so the copy stays stream-ordered after its kernels.
    auto honored_default = stream_to_tensor(t, CALIPER_BRIDGE_CAP_STREAM_ORDERED);
    REQUIRE(honored_default.has_value());
    REQUIRE(honored_default->device == CALIPER_DEV_CUDA);

    // NULL therefore can't distinguish "default stream" from "branch compiled
    // out", so the tripwire pins a NON-default pool stream: a compiled-in
    // branch must hand back exactly that stream's handle, which is never NULL.
    {
        auto pool = c10::cuda::getStreamFromPool(false, t.device().index());
        c10::cuda::CUDAStreamGuard guard(pool);
        auto honored = stream_to_tensor(t, CALIPER_BRIDGE_CAP_STREAM_ORDERED);
        REQUIRE(honored.has_value());
        REQUIRE(honored->device == CALIPER_DEV_CUDA);
        CHECK_FALSE(honored->stream == nullptr);   // FAILS if the guard compiled the branch out
        REQUIRE(honored->stream == (void*)pool.stream());
    }

    auto v1 = stream_to_tensor(t, 0);          // negotiation pin, other direction
    REQUIRE(v1.has_value());
    CHECK_FALSE(v1->stream != nullptr);
}

TEST_CASE("exportable pool: allocations are pool-backed, registry-resolvable, "
          "and export a shareable handle" * doctest::skip(!torch::cuda::is_available())) {
    caliper::adapters::ExportablePool pool(0);
    REQUIRE_MESSAGE(pool.ok(), "cuMemCreate-backed pool failed on a CUDA machine "
                               "— VMM or export unsupported by this driver?");
    at::Tensor t;
    {
        auto scope = pool.use();
        t = torch::rand({17, 9}, torch::TensorOptions()
                                     .device(torch::kCUDA).dtype(torch::kFloat32));
        // a DERIVED tensor inside the scope must also land in the pool:
        t = t.square().contiguous();
    }
    // The pool unmaps its blocks at destruction. Finish the writes to both tensors first.
    c10::cuda::getCurrentCUDAStream(t.device().index()).synchronize();
    auto hit = pool.registry().find(t.data_ptr(), t.numel() * sizeof(float));
    REQUIRE_MESSAGE(hit.has_value(),
        "pool-scoped tensor not resolvable in the AllocRegistry — "
        "MemPool routing broke (torch 2.5.1 API drift?)");
    CHECK(hit->os_handle != nullptr);
    CHECK(hit->size >= t.numel() * sizeof(float));
}

#if CALIPER_EXPORTABLE_POOL_ATEN
TEST_CASE("exportable pool: repeated allocation scopes release their Torch references") {
    if (!cuda_ok()) CALIPER_SKIP_NO_CUDA();
    namespace allocator = c10::cuda::CUDACachingAllocator;
    const c10::DeviceIndex device = 0;
    const auto options = torch::TensorOptions().device(torch::Device(torch::kCUDA, device));
    c10::MempoolId_t id{};
    {
        caliper::adapters::ExportablePool pool(device);
        REQUIRE(pool.ok());
        for (int i = 0; i < 2; ++i) {
            at::Tensor tensor;
            {
                auto scope = pool.use();
                tensor = torch::empty({17, 9}, options);
            }
            const auto hit = pool.registry().find(tensor.data_ptr(), tensor.nbytes());
            REQUIRE(hit.has_value());
            const auto segments = allocator::snapshot().segments;
            const auto segment = std::find_if(segments.begin(), segments.end(),
                [&](const auto& entry) { return entry.address == hit->base; });
            REQUIRE(segment != segments.end());
            id = segment->owner_private_pool_id;
            CHECK(allocator::getPoolUseCount(device, id) == 1);
        }
    }
    const auto segments = allocator::snapshot().segments;
    CHECK(std::none_of(segments.begin(), segments.end(),
        [&](const auto& segment) { return segment.owner_private_pool_id == id; }));
}
#endif
TEST_CASE("stream_to_tensor: cuda handoff survives a concurrently-training thread") {
    if (!cuda_ok()) CALIPER_SKIP_NO_CUDA();
    // CUDA twin of the MPS stress case above (docs/development/vulkan-and-cuda.md). On MPS the equivalent race SIGABRTed within a few hundred
    // handoffs because torch's public stream calls are not internally
    // serialized. The CUDA handoff is only a getCurrentCUDAStream() handle
    // read and CUDA driver calls are thread-safe by API contract, so no
    // serialization SHOULD be needed — this case tests that assumption
    // empirically instead of trusting it. The handoff thread runs on a
    // non-default pool stream so the carried handle is assertable (non-NULL,
    // see the tripwire case above) while the worker encodes on its own
    // thread-local current stream.
    std::atomic<bool> stop{false};
    std::thread worker([&] {
        torch::Tensor a = torch::randn({64, 64},
            torch::TensorOptions().device(torch::kCUDA));
        torch::Tensor b = torch::randn({64, 64},
            torch::TensorOptions().device(torch::kCUDA));
        while (!stop.load(std::memory_order_relaxed))
            a = torch::mm(a, b).tanh();          // endless kernel stream
    });
    torch::Tensor t = torch::ones({8, 8}, torch::TensorOptions().device(torch::kCUDA));
    auto pool = c10::cuda::getStreamFromPool(false, t.device().index());
    c10::cuda::CUDAStreamGuard guard(pool);
    for (int i = 0; i < 500; ++i) {
        auto ct = stream_to_tensor(t, CALIPER_BRIDGE_CAP_STREAM_ORDERED);
        REQUIRE(ct.has_value());
        CHECK_FALSE(ct->stream == nullptr);
    }
    stop.store(true, std::memory_order_relaxed);
    worker.join();
    torch::cuda::synchronize();                  // leave the device quiet for other cases
}

namespace {
// The cases run one at a time. Restore the process table even if a Torch call throws.
struct PoolDriver {
    using Api = caliper::adapters::detail::CuVmmApi;
    Api& api = const_cast<Api&>(*caliper::adapters::detail::load_cu_vmm());
    const Api real = api;
    ~PoolDriver() { api = real; }
};

namespace driver = caliper::adapters::detail;

struct ExportRefusal : PoolDriver {
    using Handle = driver::CUmemGenericAllocationHandle;
    using Range = std::pair<driver::CUdeviceptr, size_t>;
    static inline ExportRefusal* active;
    std::vector<Handle> refused, released;
    std::vector<Range> unmapped, freed;

    ExportRefusal() {
        active = this;
        api.cuMemExportToShareableHandle = [](void*, Handle mem, driver::CUmemAllocationHandleType,
                                              unsigned long long) {
            active->refused.push_back(mem);
            return static_cast<int>(cudaErrorNotSupported);
        };
        api.cuMemUnmap = [](driver::CUdeviceptr address, size_t bytes) {
            const auto result = active->real.cuMemUnmap(address, bytes);
            if (result == driver::kCudaSuccess) active->unmapped.emplace_back(address, bytes);
            return result;
        };
        api.cuMemAddressFree = [](driver::CUdeviceptr address, size_t bytes) {
            const auto result = active->real.cuMemAddressFree(address, bytes);
            if (result == driver::kCudaSuccess) active->freed.emplace_back(address, bytes);
            return result;
        };
        api.cuMemRelease = [](Handle mem) {
            const auto result = active->real.cuMemRelease(mem);
            if (result == driver::kCudaSuccess) active->released.push_back(mem);
            return result;
        };
    }
    ~ExportRefusal() { active = nullptr; }
};
}  // namespace

TEST_CASE("exportable pool: a failed export releases the mapping, address and allocation before return") {
    if (!cuda_ok()) CALIPER_SKIP_NO_CUDA();
    caliper::adapters::ExportablePool pool(0);
    REQUIRE(pool.ok());
    ExportRefusal record;
    auto scope = pool.use();
    const auto options = torch::TensorOptions().device(torch::Device(torch::kCUDA, 0));
    CHECK_THROWS_AS(torch::empty({1}, options), c10::Error);

    // Torch can request more than one block for one allocation. Each refusal owns its own cleanup.
    REQUIRE_FALSE(record.refused.empty());
    CHECK(record.released == record.refused);
    CHECK(record.unmapped.size() == record.refused.size());
    CHECK(record.freed == record.unmapped);
    for (const auto& range : record.unmapped)
        CHECK_FALSE(pool.registry().find(reinterpret_cast<void*>(range.first), 1).has_value());
}

#if CALIPER_EXPORTABLE_POOL_ATEN
namespace {
// Records the state of the stream at each unmap of the pool. Then it waits for the stream,
// thus no operation can write to an unmapped block when the pool itself does not wait.
struct UnmapRecord : PoolDriver {
    static UnmapRecord* active;
    const cudaStream_t stream = c10::cuda::getCurrentCUDAStream(0).stream();
    std::vector<int> states;

    UnmapRecord() {
        active = this;
        api.cuMemUnmap = [](unsigned long long address, size_t size) {
            active->states.push_back(cudaStreamQuery(active->stream));
            cudaStreamSynchronize(active->stream);
            return active->real.cuMemUnmap(address, size);
        };
    }
    ~UnmapRecord() { active = nullptr; }
};
UnmapRecord* UnmapRecord::active = nullptr;

at::Tensor pool_tensor(caliper::adapters::ExportablePool& pool) {
    auto scope = pool.use();
    return torch::ones({4096, 4096}, torch::TensorOptions().device(torch::Device(torch::kCUDA, 0)));
}
}  // namespace

TEST_CASE("exportable pool: the release waits for the operations on its blocks") {
    if (!cuda_ok()) CALIPER_SKIP_NO_CUDA();
    bool tensor_lives = false, new_thread = false;
    SUBCASE("the tensor is released before the pool") {}
    SUBCASE("the tensor lives longer than the pool") { tensor_lives = true; }
    SUBCASE("the release is on a thread that never used CUDA") { new_thread = true; }

    auto pool = std::make_unique<caliper::adapters::ExportablePool>(0);
    REQUIRE(pool->ok());
    at::Tensor out = pool_tensor(*pool);
    const at::Tensor a = torch::rand({4096, 4096}, out.options()), b = torch::rand({4096, 4096}, out.options());
    torch::mm(a, b);
    torch::cuda::synchronize();
    namespace allocator = c10::cuda::CUDACachingAllocator;
    const auto segments = allocator::snapshot().segments;
    const auto segment = std::find_if(segments.begin(), segments.end(), [&](const auto& entry) {
        return entry.address == reinterpret_cast<uintptr_t>(out.data_ptr());
    });
    REQUIRE(segment != segments.end());
    UnmapRecord record;

    // The stream waits for this flag, thus all operations are in its queue when the first one starts.
    std::atomic<bool> start{false};
    REQUIRE(cudaLaunchHostFunc(record.stream,
                               [](void* flag) { static_cast<std::atomic<bool>*>(flag)->wait(false); },
                               &start) == cudaSuccess);
    for (int i = 0; i < 50; ++i) torch::mm_out(out, a, b);
    const cudaError_t queued = cudaStreamQuery(record.stream);
    start = true;
    start.notify_one();
    REQUIRE(queued == cudaErrorNotReady);

    const auto release = [&] {
        if (!tensor_lives) out.reset();
        pool.reset();
        out.reset();
        // Only the blocks of this pool. For its other blocks Torch calls cudaFree, which waits for the device.
        allocator::emptyCache(segment->owner_private_pool_id);
    };
    if (new_thread) std::thread(release).join(); else release();
    REQUIRE(record.states.size() == 1);
    CHECK(record.states[0] == cudaSuccess);
}

TEST_CASE("exportable pool: a tensor lives longer than its pool") {
    if (!cuda_ok()) CALIPER_SKIP_NO_CUDA();
    auto pool = std::make_unique<caliper::adapters::ExportablePool>(0);
    REQUIRE(pool->ok());
    at::Tensor out = pool_tensor(*pool);
    torch::cuda::synchronize();

    UnmapRecord record;
    pool.reset();
    REQUIRE(record.states.empty());
    CHECK(out.sum().item<float>() == 4096 * 4096);
    out.reset();
    c10::cuda::CUDACachingAllocator::emptyCache();
    CHECK(record.states.size() == 1);
}

TEST_CASE("exportable pool: a block stays mapped after a failed wait") {
    if (!cuda_ok()) CALIPER_SKIP_NO_CUDA();
    auto pool = std::make_unique<caliper::adapters::ExportablePool>(0);
    REQUIRE(pool->ok());
    pool_tensor(*pool);
    torch::cuda::synchronize();

    UnmapRecord record;
    record.api.cuStreamSynchronize = [](cudaStream_t) { return static_cast<int>(cudaErrorIllegalAddress); };
    pool.reset();
    CHECK(record.states.empty());
}
#endif

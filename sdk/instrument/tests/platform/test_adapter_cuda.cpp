#include "../torch_fixture.h"
static bool cuda_ok() {
    return !caliper_test::force_no_gpu() && torch::cuda::is_available();
}
#define CALIPER_SKIP_NO_CUDA() CALIPER_SKIP_NO_GPU("no CUDA device")
#include <c10/cuda/CUDAGuard.h>
#include <c10/cuda/CUDAStream.h>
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

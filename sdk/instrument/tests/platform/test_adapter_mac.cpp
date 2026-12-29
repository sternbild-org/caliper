// Checks Metal tensor views and references to exportable storage.
#include "../torch_fixture.h"
// Device gates, with the test-only CALIPER_TEST_FORCE_NO_GPU knob folded in.
static bool mps_ok() {
    return !caliper_test::force_no_gpu() && torch::mps::is_available();
}
#define CALIPER_SKIP_NO_MPS() CALIPER_SKIP_NO_GPU("no MPS device")
TEST_CASE("mps tensor -> METAL device, storage().data pointer, matches C5 shape") {
    if (!mps_ok()) CALIPER_SKIP_NO_MPS();
    // Contiguous (H,W) f32 on MPS — the exact shape C5 builds a METAL-device
    // CaliperTensor from (ndim=2, shape={h,w}, strides={w,1}).
    torch::Tensor t = torch::arange(20, torch::TensorOptions().dtype(torch::kFloat)
                                    .device(torch::kMPS))
                          .reshape({4, 5}).contiguous();
    auto ct = to_tensor(t);
    REQUIRE(ct.has_value());
    CHECK(ct->device == CALIPER_DEV_METAL);
    CHECK(ct->data == t.storage().mutable_data());   // the MTLBuffer bridge ptr
    CHECK(ct->dtype == CALIPER_DT_F32);
    CHECK(ct->ndim == 2);
    CHECK(ct->shape[0] == 4);
    CHECK(ct->shape[1] == 5);
    CHECK(ct->strides[0] == 5);
    CHECK(ct->strides[1] == 1);
    CHECK(ct->stream == nullptr);
}

TEST_CASE("mps view with nonzero storage_offset is rejected") {
    if (!mps_ok()) CALIPER_SKIP_NO_MPS();
    torch::Tensor base = torch::arange(12, torch::TensorOptions().dtype(torch::kFloat)
                                       .device(torch::kMPS)).reshape({3, 4});
    // Row 1 onward: a contiguous slice, but its storage starts at a nonzero
    // element offset — no offset channel in CaliperTensor, so reject.
    torch::Tensor sliced = base.slice(/*dim=*/0, /*start=*/1, /*end=*/3);
    REQUIRE(sliced.is_contiguous());
    REQUIRE(sliced.storage_offset() != 0);
    CHECK_FALSE(to_tensor(sliced).has_value());

    // Clone materializes a fresh offset-0 buffer -> accepted (the repair path).
    auto fixed = to_tensor(sliced.clone());
    REQUIRE(fixed.has_value());
    CHECK(fixed->device == CALIPER_DEV_METAL);
}

TEST_CASE("stream_to_tensor: mps tensor carries the producer queue when honored; drains when not") {
    if (!mps_ok()) CALIPER_SKIP_NO_MPS();
    torch::Tensor t = torch::ones({4, 4},
        torch::TensorOptions().device(torch::kMPS)) * 2.0f;

    auto honored = stream_to_tensor(t, CALIPER_BRIDGE_CAP_STREAM_ORDERED);
    REQUIRE(honored.has_value());
    CHECK(honored->device == CALIPER_DEV_METAL);
    CHECK(honored->stream != nullptr);           // the MTLCommandQueue*

    auto v1 = stream_to_tensor(t, 0);            // negotiation pin, other direction
    REQUIRE(v1.has_value());
    CHECK(v1->stream == nullptr);
}

TEST_CASE("stream_to_tensor: handoff survives a concurrently-encoding training thread") {
    if (!mps_ok()) CALIPER_SKIP_NO_MPS();
    // Regression for the concurrent-MPS SIGABRT (MPSCore MPSPredicate.mm 'command
    // buffer already committed. State: 4'): the frame thread performs stream
    // handoffs while a worker thread — the training loop — continuously
    // enqueues MPS kernels. torch::mps::get_command_buffer() is a bare,
    // UNSERIALIZED accessor of MPSStream::_commandBuffer, so calling it here
    // raced the worker's encode/commitAndContinue blocks and MPS aborted
    // within a few hundred handoffs. The fix snapshots the producer queue
    // inside a dispatch_sync block on torch's stream dispatch queue — the
    // documented synchronization point every torch-internal encode also uses.
    std::atomic<bool> stop{false};
    std::thread worker([&] {
        torch::Tensor a = torch::randn({64, 64},
            torch::TensorOptions().device(torch::kMPS));
        torch::Tensor b = torch::randn({64, 64},
            torch::TensorOptions().device(torch::kMPS));
        while (!stop.load(std::memory_order_relaxed))
            a = torch::mm(a, b).tanh();          // endless kernel stream
    });
    torch::Tensor t = torch::ones({8, 8}, torch::TensorOptions().device(torch::kMPS));
    for (int i = 0; i < 500; ++i) {
        auto ct = stream_to_tensor(t, CALIPER_BRIDGE_CAP_STREAM_ORDERED);
        REQUIRE(ct.has_value());
        CHECK_FALSE(ct->stream == nullptr);
    }
    stop.store(true, std::memory_order_relaxed);
    worker.join();
    torch::mps::synchronize();                   // leave the device quiet for other cases
}

TEST_CASE("synced_to_tensor: drain survives a concurrently-encoding training thread") {
    if (!mps_ok()) CALIPER_SKIP_NO_MPS();
    // The drain-path twin of the stress case above (the fix backported to main
    // as 8b0a010): the frame thread
    // drains via synced_to_tensor — the route without the stream caps bit — while a
    // worker thread continuously enqueues MPS kernels.
    // torch::mps::synchronize() is just as unserialized as get_command_buffer()
    // (deviceSynchronize tail-calls MPSStream::synchronize — straight-line
    // objc_msgSends), so a bare drain corrupts the MPSCommandBuffer state the
    // same way: SIGABRT on either thread, or an AGX encoder-coalescing SIGSEGV.
    std::atomic<bool> stop{false};
    std::thread worker([&] {
        torch::Tensor a = torch::randn({64, 64},
            torch::TensorOptions().device(torch::kMPS));
        torch::Tensor b = torch::randn({64, 64},
            torch::TensorOptions().device(torch::kMPS));
        while (!stop.load(std::memory_order_relaxed))
            a = torch::mm(a, b).tanh();          // endless kernel stream
    });
    torch::Tensor t = torch::ones({8, 8}, torch::TensorOptions().device(torch::kMPS));
    for (int i = 0; i < 500; ++i) {
        auto ct = synced_to_tensor(t);
        REQUIRE(ct.has_value());
        CHECK(ct->stream == nullptr);            // drained handoff carries no stream
    }
    stop.store(true, std::memory_order_relaxed);
    worker.join();
    torch::mps::synchronize();                   // leave the device quiet for other cases
}

TEST_CASE("mps exportable pool: storage_ref extracts (buffer, size, offset) "
          "from tensor storage" * doctest::skip(!torch::mps::is_available())) {
    caliper::adapters::ExportablePool pool(0);
    REQUIRE(pool.ok());

    auto t = torch::rand({17, 9}, torch::TensorOptions()
                                      .device(torch::kMPS).dtype(torch::kFloat32));
    auto ref = caliper::adapters::ExportablePool::storage_ref(t);
    REQUIRE(ref.has_value());
    CHECK(ref->buffer == t.storage().mutable_data());   // the id<MTLBuffer> bridge pointer
    CHECK(ref->size >= (uint64_t)t.numel() * sizeof(float));
    CHECK(ref->offset == 0);

    // a slice that shares storage carries its byte offset — this is exactly
    // what the (alloc, offset) addressing fixes vs the offset-rejecting v1 path
    auto view = t.reshape({17 * 9}).slice(0, 9, 18);    // storage_offset 9 elements
    auto vref = caliper::adapters::ExportablePool::storage_ref(view);
    REQUIRE(vref.has_value());
    CHECK(vref->buffer == ref->buffer);
    CHECK(vref->offset == 9 * sizeof(float));

    // rejections: CPU tensor, non-contiguous
    CHECK_FALSE(caliper::adapters::ExportablePool::storage_ref(
        torch::rand({4, 4})).has_value());
    CHECK_FALSE(caliper::adapters::ExportablePool::storage_ref(
        t.transpose(0, 1)).has_value());

    // to_bridge against a null (default) Bridge declines without crashing
    caliper::Bridge nobridge{};
    CHECK_FALSE(pool.to_bridge(nobridge, t).has_value());
}

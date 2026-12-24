// Unit tests for the instrument-side torch adapter (sdk/instrument/include/caliper/adapters/
// torch.hpp). This target links libtorch, so it lives in its OWN binary
// (caliper_torch_tests, ctest label "torch") to keep
// the fast unit suite free of the torch link cost.
//
#define DOCTEST_CONFIG_IMPLEMENT
#include "torch_fixture.h"

TEST_CASE("cpu f32 2D round-trips field-by-field, zero-copy") {
    // A contiguous (3,4) f32 CPU tensor with known values.
    torch::Tensor t = torch::arange(12, torch::kFloat).reshape({3, 4}).contiguous();

    auto ct = to_tensor(t);
    REQUIRE(ct.has_value());
    CHECK(ct->struct_size == sizeof(CaliperTensor));
    CHECK(ct->data == t.data_ptr());          // aliases, no copy
    CHECK(ct->dtype == CALIPER_DT_F32);
    CHECK(ct->ndim == 2);
    CHECK(ct->shape[0] == 3);
    CHECK(ct->shape[1] == 4);
    CHECK(ct->strides[0] == 4);               // elements, row-major
    CHECK(ct->strides[1] == 1);
    CHECK(ct->device == CALIPER_DEV_CPU);
    CHECK(ct->device_index == 0);
    CHECK(ct->stream == nullptr);
}

TEST_CASE("non-contiguous cpu tensor is rejected (adapter never copies)") {
    torch::Tensor t = torch::arange(12, torch::kFloat).reshape({3, 4});
    torch::Tensor view = t.t();               // transpose -> non-contiguous view
    REQUIRE_FALSE(view.is_contiguous());
    CHECK_FALSE(to_tensor(view).has_value());

    // The exemplar repair: caller makes the copy visible with .contiguous().
    auto fixed = to_tensor(view.contiguous());
    REQUIRE(fixed.has_value());
    CHECK(fixed->shape[0] == 4);
    CHECK(fixed->shape[1] == 3);
}

TEST_CASE("dtype map matrix: the six v1 dtypes map, others reject") {
    struct Case { torch::ScalarType st; CaliperDType dt; };
    const Case ok[] = {
        {torch::kFloat,    CALIPER_DT_F32},
        {torch::kHalf,     CALIPER_DT_F16},
        {torch::kBFloat16, CALIPER_DT_BF16},
        {torch::kLong,     CALIPER_DT_I64},
        {torch::kInt,      CALIPER_DT_I32},
        {torch::kByte,     CALIPER_DT_U8},
    };
    for (const auto& c : ok) {
        auto ct = to_tensor(torch::zeros({2, 2}, torch::dtype(c.st)));
        REQUIRE(ct.has_value());
        CHECK(ct->dtype == c.dt);
    }
    // Unsupported dtypes are rejected, not coerced.
    CHECK_FALSE(to_tensor(torch::zeros({2, 2}, torch::kDouble)).has_value());
    CHECK_FALSE(to_tensor(torch::zeros({2, 2}, torch::kBool)).has_value());
}

TEST_CASE("ndim > 8 is rejected") {
    auto t9 = torch::zeros({1, 1, 1, 1, 1, 1, 1, 1, 1}, torch::kFloat);  // 9 dims
    REQUIRE(t9.dim() == 9);
    CHECK_FALSE(to_tensor(t9).has_value());

    auto t8 = torch::zeros({1, 1, 1, 1, 1, 1, 1, 2}, torch::kFloat);     // 8 dims
    REQUIRE(t8.dim() == 8);
    CHECK(to_tensor(t8).has_value());
}

TEST_CASE("synced_to_tensor matches to_tensor for a cpu tensor (no sync needed)") {
    torch::Tensor t = torch::ones({2, 3}, torch::kFloat).contiguous();
    auto a = synced_to_tensor(t);
    auto b = to_tensor(t);
    REQUIRE(a.has_value());
    REQUIRE(b.has_value());
    CHECK(a->data == b->data);
    CHECK(a->device == CALIPER_DEV_CPU);
}

TEST_CASE("stream_to_tensor: no caps bit -> exactly the v1 drained handoff (stream NULL)") {
    torch::Tensor t = torch::arange(12, torch::kFloat).reshape({3, 4}).contiguous();
    auto ct = stream_to_tensor(t, 0);
    REQUIRE(ct.has_value());
    CHECK(ct->stream == nullptr);
    CHECK(ct->device == CALIPER_DEV_CPU);
    CHECK(ct->data == t.data_ptr());
}

TEST_CASE("stream_to_tensor: cpu tensor never carries a stream, even when honored") {
    torch::Tensor t = torch::arange(12, torch::kFloat).reshape({3, 4}).contiguous();
    auto ct = stream_to_tensor(t, CALIPER_BRIDGE_CAP_STREAM_ORDERED);
    REQUIRE(ct.has_value());
    CHECK(ct->stream == nullptr);
}


CALIPER_GPU_TEST_MAIN()

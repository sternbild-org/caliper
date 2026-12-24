#include "torch_support.h"

TEST_CASE("from_torch converts contiguous, strided, and typed CPU tensors cleanly") {
    auto t_base = torch::arange(1, 7, torch::kFloat32).reshape({3, 2});
    auto t_strided = t_base.t();  // shape (2, 3), non-contiguous
    CHECK_FALSE(t_strided.is_contiguous());
    auto tv = caliper::from_torch(t_strided);
    CHECK(tv.device.is_cpu());
    CHECK(tv.dtype == caliper::DType::F32);
    CHECK(tv.shape == std::vector<int64_t>{2, 3});
    CHECK_FALSE(tv.is_contiguous());
    CHECK(tv.data != nullptr);

    auto t_u8 = torch::zeros({4, 5, 3}, torch::kUInt8);
    auto tv_u8 = caliper::from_torch(t_u8);
    CHECK(tv_u8.dtype == caliper::DType::U8);
    CHECK(tv_u8.shape == std::vector<int64_t>{4, 5, 3});
}


TEST_CASE("regression: WatchHandle outliving a destroyed Session does not UAF") {
    TinyConvNet model;
    caliper::WatchHandle handle;
    {
        caliper::Session ephemeral;
        caliper::WatchOptions wopts;
        wopts.gradients = true;
        wopts.rate_hz = 0.0;
        wopts.session = &ephemeral;
        handle = caliper::watch(*model, wopts);
        REQUIRE(handle.active());
    }
    // Session is now destroyed; forward pass and handle.remove() must be safe no-ops.
    auto x = torch::randn({2, 1, 4, 4});
    auto y = model->forward(x);
    CHECK(y.sizes() == torch::IntArrayRef({2, 10}));
    handle.remove();
    CHECK_FALSE(handle.active());
}

#ifdef CALIPER_CPP_CUDA_READER
#include "compute/device/cuda/cuda_driver.h"
#endif

// This part of the view test needs the independent reader and a device
// with page table access. The ordinary copy cases run on either build.
std::string mapped_slot_folder(int ordinal) {
#ifdef CALIPER_CPP_CUDA_READER
    if (caliper_host::cudadrv::query_device(ordinal).ats_access)
        return CALIPER_CPP_TEST_SCRATCH_DIR;
#else
    (void)ordinal;
#endif
    return {};
}

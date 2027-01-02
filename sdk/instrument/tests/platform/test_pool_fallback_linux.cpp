// The pool caches its driver table for the process. Only this executable hides the export operation.
#define DOCTEST_CONFIG_IMPLEMENT
#include "../torch_fixture.h"

#include <cstring>

namespace {
bool requested_export = false;
}

extern "C" void* __real_dlsym(void*, const char*);
extern "C" void* __wrap_dlsym(void* library, const char* name) {
    if (std::strcmp(name, "cuMemExportToShareableHandle") == 0) {
        requested_export = true;
        return nullptr;
    }
    return __real_dlsym(library, name);
}

TEST_CASE("exportable pool: a missing export operation leaves allocation with Torch") {
    if (caliper_test::force_no_gpu() || !torch::cuda::is_available())
        CALIPER_SKIP_NO_GPU("no CUDA device");

    caliper::adapters::ExportablePool pool(0);
    REQUIRE(requested_export);
    REQUIRE_FALSE(pool.ok());
    auto scope = pool.use();
    const auto tensor = torch::ones({1}, torch::TensorOptions().device(torch::Device(torch::kCUDA, 0)));
    CHECK(tensor.item<float>() == 1.f);
    CHECK_FALSE(pool.registry().find(tensor.data_ptr(), tensor.nbytes()).has_value());
}

CALIPER_GPU_TEST_MAIN()

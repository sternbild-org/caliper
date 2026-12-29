// The embed suite owns the test data and runs one core at a time.
// The C programs check the Arrow count and the raw canvas color.
#include "support/gpu_skip.h"

extern "C" int host_metrics_example(void);
extern "C" int my_embedder_example(void);
extern "C" int check_embed_version(void);

TEST_CASE("embed/metrics: the example reads all loss samples from the job") {
    CHECK(host_metrics_example() == 0);
}

TEST_CASE("embed/views: the C example reads the first ramp color" * doctest::test_suite("gpu")) {
    // The library must match the example even on a host without a canvas.
    REQUIRE(check_embed_version() == 1);
    if (caliper_test::force_no_gpu()) {
        CALIPER_SKIP_NO_GPU("the test requests a GPU skip");
    }
    const int status = my_embedder_example();
    if (status == 2) {
        CALIPER_SKIP_NO_GPU("the example could not attach an offscreen canvas");
    }
    CHECK(status == 0);
}

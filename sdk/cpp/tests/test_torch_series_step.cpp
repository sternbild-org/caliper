// Tensor helpers pass the same default and explicit options to either session.
#include "torch_support.h"

TEST_CASE("the Torch series helpers default to batch append and accept one value at a step") {
    auto& run = caliper::default_run();
    const auto batch = torch::ones({2});
    CHECK(caliper::series(run, batch, "torch index"));
    CHECK(caliper::series(batch, "torch default"));
    caliper::SeriesOptions opts;
    opts.step = 7;
    CHECK_THROWS_AS(caliper::series(batch, "torch batch", opts), std::invalid_argument);
    CHECK(caliper::series(run, batch[0], "torch single", opts));
    CHECK(caliper::series(batch[1], "torch single", opts));
}

// Each public series call defaults to the append index and accepts the same step option.
#include <caliper/caliper.hpp>
#include <doctest/doctest.h>

#include <limits>
#include <stdexcept>
#include <vector>

TEST_CASE("the run and the free functions append by index") {
    auto& run = caliper::default_run();
    const std::vector<float> values{1, 2};
    const auto tensor = caliper::TensorView::from_vector(values);
    CHECK_FALSE(caliper::SeriesOptions{}.step.has_value());
    CHECK(run.series(1., "index"));
    CHECK(run.series(values.data(), values.size(), "index"));
    CHECK(run.series(tensor, "index"));
    CHECK(caliper::series(1., "default"));
    CHECK(caliper::series(values.data(), values.size(), "default"));
    CHECK(caliper::series(tensor, "default"));

    caliper::SeriesOptions opts;
    opts.step = 0;
    run.remove("index");
    CHECK_THROWS_AS(run.series(1., "index", opts), std::invalid_argument);
    CHECK_THROWS_AS(caliper::series(1., "default", opts), std::invalid_argument);
}

TEST_CASE("a step accepts a single value across repeats, gaps and a checkpoint restore") {
    auto& run = caliper::default_run();
    const std::vector<float> values{1, 2};
    caliper::SeriesOptions opts;
    opts.step = -1;
    CHECK_THROWS_AS(run.series(1., "single", opts), std::invalid_argument);
    opts.step = 0;
    CHECK_THROWS_AS(run.series(values.data(), 2, "single", opts), std::invalid_argument);
    CHECK_THROWS_AS(run.series(caliper::TensorView::from_vector(values), "single", opts), std::invalid_argument);
    CHECK(run.series(values.data(), 1, "single", opts));
    opts.step = std::numeric_limits<int64_t>::max();
    CHECK(run.series(1., "single", opts));
    opts.step = 9;
    CHECK(run.series(2., "single", opts));
    CHECK(run.series(3., "single", opts));
    CHECK_THROWS_AS(caliper::series(1., "single"), std::invalid_argument);
}

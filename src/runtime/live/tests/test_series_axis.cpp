// The live chart publishes coordinates and values together, even when a replacement is incomplete.
#include "runtime/live/live_value_payload.h"

#include <doctest/doctest.h>

#include <string>

TEST_CASE("a sparse series picks the nearest sample and keeps the previous complete line") {
    float values[] = {1, 2, 3};
    CaliperTensor tensor{};
    tensor.struct_size = sizeof tensor;
    tensor.device = CALIPER_DEV_CPU;
    tensor.dtype = CALIPER_DT_F32;
    tensor.data = values;
    tensor.ndim = 1;
    tensor.shape[0] = 3;
    tensor.strides[0] = 1;
    CaliperLiveSeriesSnapshot update{};
    auto& snapshot = update.base;
    snapshot.struct_size = sizeof update;
    snapshot.data = &tensor;
    snapshot.kind = CALIPER_LIVE_KIND_SERIES;
    snapshot.series_total = 3;
    caliper_live_views::ValuePayload line;
    std::string reason;
    int64_t steps[] = {0, 5, 30};
    update.axis = {steps, 0};
    REQUIRE(line.apply_series(snapshot, &reason));
    CHECK(line.step(line.nearest(7)) == 5);
    CHECK(line.step(line.nearest(28)) == 30);
    steps[2] = 5;
    values[2] = 99;
    CHECK_FALSE(line.apply_series(snapshot, &reason));
    CHECK(line.step(2) == 30);
    CHECK(line.samples()[2] == 3);
    steps[0] = 9;
    update.axis.replace_from = 7;
    snapshot.series_total = 1;
    values[0] = 4;
    REQUIRE(line.apply_series(snapshot, &reason));
    CHECK(line.axis()->steps == std::vector<int64_t>{0, 5, 9});
    CHECK(line.samples() == std::vector<float>{1, 2, 4});
}

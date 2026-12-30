// Frame-thread cases compare copied samples and their limits with the source tensor.
#include "runtime/live/live_value_payload.h"

#include <doctest/doctest.h>

namespace {
CaliperTensor samples(float* values, int64_t size) {
    CaliperTensor data{};
    data.struct_size = sizeof data;
    data.device = CALIPER_DEV_CPU;
    data.dtype = CALIPER_DT_F32;
    data.data = values;
    data.ndim = 1;
    data.shape[0] = size;
    data.strides[0] = 1;
    return data;
}
}  // namespace

TEST_CASE("live series owns the last ring window in step order") {
    float buffer[] = {-1, 40, 50, 30};
    auto data = samples(buffer, 3);
    CaliperLiveSnapshot s{};
    s.data = &data;
    s.kind = CALIPER_LIVE_KIND_SERIES;
    s.data_offset = sizeof(float);
    s.series_total = 5;
    caliper_live_views::ValuePayload payload;
    std::string why;
    REQUIRE(payload.apply_series(s, &why));
    buffer[1] = 0;
    CHECK(payload.start() == 2);
    CHECK(payload.samples() == std::vector<float>{30, 40, 50});
}

TEST_CASE("live histogram orders reversed bounds without reversing bin counts") {
    float bins[] = {5, 3};
    float limits[] = {6, -2};
    auto data = samples(bins, 2);
    CaliperLiveSnapshot s{};
    s.data = &data;
    s.kind = CALIPER_LIVE_KIND_HISTOGRAM;
    s.stats = limits;
    s.stats_count = 2;
    caliper_live_views::ValuePayload payload;
    std::string why;
    REQUIRE(payload.apply_histogram(s, &why));
    CHECK(payload.low() == -2);
    CHECK(payload.high() == 6);
    CHECK(payload.samples() == std::vector<float>{5, 3});
}

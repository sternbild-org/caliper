// A local reader takes only the retained values after a checkpoint restore.
#include <caliper/caliper.hpp>
#include <caliper/live.h>
#include <doctest/doctest.h>

#include "sending_support.h"
#include "support/live_viewer.h"

#include <string>
#include <unistd.h>

TEST_CASE("a local series replaces the tail and its repeated last sample") {
    Run run;
    caliper::LocalOptions local;
    local.session = "series-step-" + std::to_string(getpid());
    local.data_dir = CALIPER_CPP_TEST_SCRATCH_DIR;
    run.open_local(local);
    caliper::SeriesOptions opts;
    opts.step = 0;
    REQUIRE(run.series(1., "rewind", opts));
    opts.step = 12;
    REQUIRE(run.series(2., "rewind", opts));
    opts.step = 7;
    REQUIRE(run.series(3., "rewind", opts));
    REQUIRE(run.series(4., "rewind", opts));

    std::string why;
    auto memory = caliper_test::read_session(local.data_dir, local.session, &why);
    REQUIRE_MESSAGE(memory, why);
    const auto* entry = memory.entry("rewind");
    REQUIRE(entry);
    const auto segment = memory.segment(*entry);
    REQUIRE(segment);
    const auto* base = static_cast<const uint8_t*>(segment.get());
    const auto* header = reinterpret_cast<const CaliperLiveSegmentHeader*>(base);
    // The original slot still serves a reader that expects appends.
    REQUIRE(header->slot[0].series_total == 4);
    const auto* legacy = reinterpret_cast<const float*>(base + header->slot_offset[0]);
    CHECK(std::vector<float>(legacy, legacy + 4) == std::vector<float>{1, 2, 3, 4});
    REQUIRE(header->struct_size == sizeof(CaliperLiveSeriesHeader));
    const auto* series = reinterpret_cast<const CaliperLiveSeriesHeader*>(base);
    REQUIRE(series->revision == header->seq);
    REQUIRE(series->count == 2);
    const auto layout = caliper_live::make_layout(header->payload_bytes, 0, 1, true);
    const auto* steps = reinterpret_cast<const int64_t*>(base + layout.series_offset);
    const auto* samples = reinterpret_cast<const float*>(steps + caliper::kSeriesLocalCapacity);
    CHECK(steps[0] == 0);
    CHECK(steps[1] == 7);
    CHECK(samples[0] == 1.f);
    CHECK(samples[1] == 4.f);
}

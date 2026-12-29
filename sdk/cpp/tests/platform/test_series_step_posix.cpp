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
    REQUIRE(header->slot[0].series_total == 2);
    const auto* samples = reinterpret_cast<const float*>(base + header->slot_offset[0]);
    CHECK(samples[0] == 1.f);
    CHECK(samples[1] == 4.f);
}

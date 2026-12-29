// The reader can reset a measurement window while the GPU still owns a submission.
#include "runtime/renderer/frame_statistics.h"

#include <doctest/doctest.h>

TEST_CASE("A late GPU result stays out of the next frame record") {
    using Statistics = caliper_host::FrameStatistics;
    Statistics stats(true);
    caliper_host::HostRenderer::FrameStats record;
    const auto first = stats.sample(Statistics::GpuKind::frame);
    stats.update("compute-imported");
    stats.end_frame();
    REQUIRE(stats.snapshot(&record, true));
    CHECK(record.frames == 1);
    CHECK(record.frame_gpu_n == 0);
    CHECK(record.frame_gpu_ms_p50 < 0);
    REQUIRE(record.updates.size() == 1);
    CHECK(record.updates.front().first == "compute-imported");

    const auto second = stats.sample(Statistics::GpuKind::frame);
    stats.end_frame();
    // Distinct sample values identify the submissions even in reverse completion order.
    second.complete(2);
    first.complete(1);
    REQUIRE(stats.snapshot(&record, false));
    CHECK(record.frames == 1);
    CHECK(record.frame_gpu_n == 1);
    CHECK(record.frame_gpu_ms_p50 == 2);
    CHECK(record.updates.empty());
}

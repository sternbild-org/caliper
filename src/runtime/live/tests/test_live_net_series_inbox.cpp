// Check that a frame receives series values and their step stamps together.
#include "runtime/live/live_net_series_inbox.h"

#include "compute/device/device_adapter.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <deque>
#include <vector>

using caliper_live::NetDevice;
using caliper_live::NetSeriesInbox;
using caliper_live::NetSource;
using caliper_live::SeriesDelta;
using caliper_live::Snapshot;

TEST_CASE("a series delta can replace a step without changing the end of the ring") {
    NetDevice device{caliper::device::find(caliper::device::host_kind), {}};
    REQUIRE(device.adapter);
    NetSeriesInbox inbox;
    inbox.push({0, {1.0f, 2.0f, 3.0f}, {10, 20, 30}}, 100);
    inbox.push({1, {4.0f}, {25}}, 200);
    std::deque<SeriesDelta> batch;
    uint64_t stamp = 0;
    inbox.drain(batch, stamp);
    Snapshot snapshot;
    REQUIRE(inbox.apply(device, batch, 2, stamp, &snapshot));
    CHECK(snapshot.seq == 2);
    CHECK(snapshot.stamp_ns == 200);
    CHECK(snapshot.series_total == 3);
    CHECK(snapshot.step == 30);
    CHECK(snapshot.copied_bytes == 4 * sizeof(float));
    std::vector<int64_t> steps;
    REQUIRE(inbox.steps(0, 3, &steps));
    const std::vector<int64_t> expected{10, 25, 30};
    CHECK(steps == expected);
    CHECK_FALSE(inbox.steps(0, 4, &steps));
}

TEST_CASE("a series inbox drops a pending delta outside the newest ring window") {
    NetSeriesInbox inbox;
    inbox.push({0, {1.0f}, {}}, 10);
    inbox.push({NetSource::kSeriesRing, {2.0f}, {}}, 20);
    std::deque<SeriesDelta> batch;
    uint64_t stamp = 0;
    inbox.drain(batch, stamp);
    REQUIRE(batch.size() == 1);
    CHECK(batch.front().start == NetSource::kSeriesRing);
    CHECK(stamp == 20);
}

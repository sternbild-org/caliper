// A complete step update replaces the tail of the line that the viewer still holds.
#include "runtime/live/live_net_series_inbox.h"

#include "compute/device/device_adapter.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

TEST_CASE("an incomplete step update leaves the old series intact across a restart") {
    using namespace caliper_live;
    NetDevice device{caliper::device::find(caliper::device::host_kind), {}};
    REQUIRE(device.adapter);
    NetSeriesInbox inbox;
    Snapshot snapshot;
    REQUIRE(inbox.apply(device, {{0, {1, 2, 3}, {0, 5, 9}, 0}}, 1, 0, &snapshot));
    CHECK_FALSE(inbox.apply(device, {{0, {7, 8}, {3}, 3}}, 2, 0, &snapshot));
    std::vector<int64_t> steps;
    REQUIRE(inbox.steps(0, 3, &steps));
    CHECK(steps == std::vector<int64_t>{0, 5, 9});
    REQUIRE(inbox.apply(device, {{0, {7, 8}, {3, 12}, 3}}, 3, 0, &snapshot));
    REQUIRE(inbox.steps(0, 3, &steps));
    CHECK(steps == std::vector<int64_t>{0, 3, 12});
    REQUIRE(inbox.apply(device, {{0, {4}, {3}, 3}}, 4, 0, &snapshot));
    CHECK(snapshot.series_total == 2);
    CHECK(snapshot.step == 3);
    REQUIRE(inbox.steps(0, 2, &steps));
    CHECK(steps == std::vector<int64_t>{0, 3});
}

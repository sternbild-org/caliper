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

TEST_CASE("a slow frame keeps the earliest cut of several complete updates") {
    using namespace caliper_live;
    NetSeriesInbox inbox;
    inbox.push({0, {1, 2}, {3, 8}, 2}, 1);
    inbox.push({0, {3}, {7}, 7}, 2);
    inbox.push({0, {4}, {7}, 7}, 3);
    inbox.push({0, {5}, {}, 1}, 4);
    std::deque<SeriesDelta> deltas;
    uint64_t stamp = 0;
    inbox.drain(deltas, stamp);
    REQUIRE(deltas.size() == 1);
    CHECK(stamp == 3);
    CHECK(deltas.front().replace_from == 2);
    CHECK(deltas.front().steps == std::vector<int64_t>{3, 7});
    CHECK(deltas.front().values == std::vector<float>{1, 4});
}

TEST_CASE("a series publishes only the last part of a complete wire update") {
    using namespace caliper_live;
    using namespace caliper_net::wire;
    SeriesParts parts;
    Series message;
    int64_t step = 9;
    float value = 3;
    message.start = 2;
    message.total = 4;
    message.replace_from = 7;
    message.values = Section::make("values", CALIPER_NET_DTYPE_F32, {1}, &value, sizeof value);
    message.steps = Section::make("steps", CALIPER_NET_DTYPE_I64, {1}, &step, sizeof step);
    CHECK_FALSE(parts.receive(message));
    step = 17;
    value = 4;
    ++message.start;
    auto update = parts.receive(message);
    REQUIRE(update);
    CHECK(update->replace_from == 7);
    CHECK(update->steps == std::vector<int64_t>{9, 17});
    CHECK(update->values == std::vector<float>{3, 4});
    message.steps.reset();
    message.replace_from.reset();
    message.stamp = Section::make("stamp", CALIPER_NET_DTYPE_I64, {1}, &step, sizeof step);
    const auto index = NetSeriesInbox::decode(message, true);
    CHECK_FALSE(index.replace_from);
    CHECK(index.steps == std::vector<int64_t>{17});
}

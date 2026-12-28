// Check the receiver and frame handoff with host memory.
#include "runtime/live/live_net_snapshot_slots.h"

#include "compute/device/device_adapter.h"

#include <doctest/doctest.h>

#include <cstdint>

namespace {

using caliper_live::NetSnapshotSlots;
using caliper_live::Snapshot;
namespace wire = caliper_net::wire;

void publish(NetSnapshotSlots& slots, uint64_t producer, uint64_t sequence) {
    caliper_live::NetDevice device{caliper::device::find(caliper::device::host_kind), {}};
    REQUIRE(device.adapter);
    const float xy[] = {float(producer), 2.0f};
    wire::Snapshot s;
    s.seq = producer;
    s.data = wire::Section::make("data", CALIPER_NET_DTYPE_F32, {1, 2}, xy, sizeof xy);
    const auto layout = NetSnapshotSlots::layout(s, CALIPER_LIVE_KIND_POINTS, false);
    const auto index = slots.free_slot();
    REQUIRE(index != CALIPER_LIVE_SLOT_NONE);
    uint64_t cap = 0;
    REQUIRE(slots.write(index, layout, s, device, cap));
    slots.show(s);
    slots.publish(index, layout, s.seq, sequence);
}

TEST_CASE("the network receiver keeps both claims until a frame accepts or cancels the new one") {
    NetSnapshotSlots slots;
    Snapshot first, second;
    CHECK_FALSE(slots.take(0, &first));
    publish(slots, 1, 1);
    REQUIRE(slots.take(0, &first));
    publish(slots, 2, 2);
    REQUIRE(slots.take(1, &second));
    publish(slots, 3, 3);
    CHECK(slots.free_slot() != first.slot);
    CHECK(slots.free_slot() != second.slot);
    publish(slots, 4, 4);
    CHECK(static_cast<const float*>(first.host_base)[0] == 1.0f);
    CHECK(static_cast<const float*>(second.host_base)[0] == 2.0f);
    slots.unclaim();
    CHECK(slots.free_slot() == second.slot);
    REQUIRE(slots.take(2, &second));
    CHECK(second.seq == 4);
    CHECK(second.points_dims == 2);
    CHECK(static_cast<const float*>(second.host_base)[2] == 0.0f);
    slots.release_prev();
    CHECK(slots.free_slot() == first.slot);
    CHECK_FALSE(slots.take(4, &second));
}

TEST_CASE("a new producer starts a fresh sequence without a false gap") {
    NetSnapshotSlots slots;
    publish(slots, 5, 1);
    publish(slots, 8, 2);
    CHECK(slots.producer_dropped() == 2);
    wire::Event event;
    slots.describe_event(event, 1, false, CALIPER_LIVE_KIND_POINTS, {});
    CHECK(event.seq == 8);
    slots.reset_producer();
    publish(slots, 20, 3);
    CHECK(slots.producer_dropped() == 2);
}

}  // namespace

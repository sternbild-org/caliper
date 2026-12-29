// Check resource order and the lifetime of bytes from a network frame.
#include "runtime/live/live_net_resource_inbox.h"

#include <doctest/doctest.h>

#include <cstdint>

using caliper_live::NetResourceInbox;
namespace wire = caliper_net::wire;

TEST_CASE("a newer resource keeps its first place in the queue and owns its bytes") {
    NetResourceInbox inbox;
    NetResourceInbox::Parts parts;
    uint8_t bytes[] = {1, 2, 3, 4};
    wire::Resource part;
    part.program = "draw";
    part.count = 1;
    part.stride = sizeof bytes;
    part.data.data = bytes;
    part.data.size = sizeof bytes;

    for (const char* name : {"points", "colors", "points"}) {
        ++part.step;
        bytes[0] = static_cast<uint8_t>(part.step);
        part.resource = name;
        wire::WholeResource whole;
        REQUIRE(parts.complete(part, &whole));
        inbox.publish(part.program + "/" + name, NetResourceInbox::receive(whole));
    }
    bytes[0] = 0;
    const auto batch = inbox.take();
    REQUIRE(batch.size() == 2);
    CHECK(batch[0].resource == "points");
    CHECK(batch[0].step == 3);
    REQUIRE(batch[0].bytes);
    REQUIRE(batch[0].bytes->size() == sizeof bytes);
    CHECK(batch[0].bytes->front() == 3);
    CHECK(batch[1].resource == "colors");
    CHECK(batch[1].step == 2);
    CHECK(inbox.take().empty());
}

TEST_CASE("a new connection discards an incomplete resource version") {
    NetResourceInbox::Parts parts;
    wire::Resource part;
    part.program = "draw";
    part.resource = "points";
    part.count = 2;
    part.stride = 4;
    const uint8_t bytes[] = {1, 2, 3, 4};
    part.data.data = bytes;
    part.data.size = sizeof bytes;
    part.split = wire::Resource::Split{1, 0, 2, 0};
    wire::WholeResource whole;
    CHECK_FALSE(parts.complete(part, &whole));
    SUBCASE("the same connection completes the version") {
        part.split = wire::Resource::Split{1, 1, 2, 1};
        REQUIRE(parts.complete(part, &whole));
        REQUIRE(whole.keep);
        CHECK(whole.keep->size() == 2 * sizeof bytes);
    }
    SUBCASE("a second part on a new connection does not complete it") {
        parts.reset();
        part.split = wire::Resource::Split{1, 1, 2, 1};
        CHECK_FALSE(parts.complete(part, &whole));
    }
}

#include <doctest/doctest.h>

#include "core/stores/feed_store.h"

using caliper_host::FeedStore;

TEST_CASE("feed provider: absent on hosts without a provider (zero channels)") {
    FeedStore store;
    uint32_t count = store.channel_count();
    uint32_t caps = store.caps();
    CHECK(count == 0u);
    CHECK(caps == 0u);
    MESSAGE("no telemetry provider on this platform — feed stays inert");
}

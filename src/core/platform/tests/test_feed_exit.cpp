// The store must outlive the sampler. The case ends with the feed active, and
// CTest checks that the process keeps the result of main through teardown.
#include <doctest/doctest.h>

#include "core/platform/feed_provider.h"
#include "core/stores/feed_store.h"

TEST_CASE("feed: the process can exit while the sampler is active") {
    static caliper_host::FeedStore store;
    caliper_host::feed_provider_start(store);
    CHECK(store.caps() == CALIPER_FEED_CAP_LIVE);
}

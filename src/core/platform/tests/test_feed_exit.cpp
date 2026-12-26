// The store must outlive the sampler. Return with the feed active and let
// CTest check that the process keeps the result of main through teardown.
#include "core/platform/feed_provider.h"
#include "core/stores/feed_store.h"

#include <cstdlib>

int main() {
    static caliper_host::FeedStore store;
    caliper_host::feed_provider_start(store);
    return store.caps() == CALIPER_FEED_CAP_LIVE ? EXIT_SUCCESS : EXIT_FAILURE;
}

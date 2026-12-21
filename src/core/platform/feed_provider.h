// Host services serialize start and stop. The store outlives the sampler.
// Stop joins the writer. A restart on the same store preserves its sequences.
#pragma once

namespace caliper_host {
class FeedStore;
void feed_provider_start(FeedStore& store);
void feed_provider_stop();
}  // namespace caliper_host

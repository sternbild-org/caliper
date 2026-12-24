#pragma once

namespace caliper_host {
class FeedStore;

// Register only sensors that the process can read without extra privileges.
// Call after the store exists. The same store can serve a later host session.
void feed_provider_start(FeedStore& store);
// Join the sampler before the store or its dependencies go away.
void feed_provider_stop();
}

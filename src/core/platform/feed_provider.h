#pragma once

#include <cstdint>
#include <functional>

namespace caliper_host {
class FeedStore;

// The result of one read of a registered channel: the seq of its sample, or 0
// when the sensor gave no value. Each tick gives one result for each channel.
using FeedReadResult = std::function<void(const char* channel, uint64_t seq)>;

// Register only sensors that the process can read without extra privileges.
// Call after the store exists. The same store can serve a later host session.
// The sampler thread calls `on_read` after it pushes the sample.
void feed_provider_start(FeedStore& store, FeedReadResult on_read = {});
// Join the sampler before the store or its dependencies go away. No result
// follows the return.
void feed_provider_stop();
}

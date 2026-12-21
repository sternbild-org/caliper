// Hosts without a sensor API have an empty feed.
#include "core/platform/feed_provider.h"

namespace caliper_host {
void feed_provider_start(FeedStore&) {}
void feed_provider_stop() {}
}  // namespace caliper_host

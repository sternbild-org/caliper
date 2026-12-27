#include "core/platform/feed_provider.h"

namespace caliper_host {
// Linux has no telemetry provider. Keep the store empty.
void feed_provider_start(FeedStore&, FeedReadResult) {}
void feed_provider_stop() {}
}

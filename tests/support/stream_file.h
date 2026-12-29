#pragma once
// The part of a stream file that depends on the platform. The app lists only a file in the form that
// caliper.serve() writes there (src/compute/live/platform/live_stream_discovery_*.cpp).
#include "protocol/net/json.h"

namespace caliper_test {

// Puts the version of the form into `record`, with each key that the platform adds. On Linux it also
// locks the open file `fd`. The lock shows that the producer runs, thus `fd` stays open until the
// process ends. False when the platform refuses the lock or gives no identity.
bool own_stream_file(int fd, caliper_net::Json& record);

}  // namespace caliper_test

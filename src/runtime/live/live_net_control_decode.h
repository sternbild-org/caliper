// Decode run state, parameters and actions for a live view.
// Any thread can lend the message for this call. The caller owns the values.
// Missing fields keep their defaults.
#pragma once

#include "compute/live/live_source.h"
#include "protocol/net/wire.h"

namespace caliper_live {

Controls decode_control_values(const caliper_net::wire::Controls& c);

}  // namespace caliper_live

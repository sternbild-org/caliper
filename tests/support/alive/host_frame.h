// The host tests supply the input for one frame at a time.
#pragma once

#include "app/alive/alive_host.h"

namespace alive_test {

void turn(caliper_alive::AliveHost& host, const caliper_alive::AliveHostFrameInput& in);

}  // namespace alive_test

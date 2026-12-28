// The host tests supply the input for one frame at a time.
#include "support/alive/host_frame.h"

namespace alive_test {

// One frame of the app. A test without a session publishes nothing between the two.
void turn(caliper_alive::AliveHost& host, const caliper_alive::AliveHostFrameInput& in) {
    host.sync(in);
    host.show(in);
}

}  // namespace alive_test

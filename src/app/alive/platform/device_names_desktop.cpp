// Uses CPU as the fallback label for a local device.
// The function uses no shared state.
#include "app/alive/connection_pill.h"

namespace caliper_alive {
bool default_to_metal() { return false; }
}

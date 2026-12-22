#include "app/builder/platform/install.h"

namespace caliper_host {
// Windows refuses setup commands before a helper can start.
void end_child(std::int64_t) {}
}

// Mac child processes use POSIX_SPAWN_CLOEXEC_DEFAULT. The descriptor
// device duplicates the open file and thus preserves its append flag.
#include "core/stores/platform/descriptor_posix.h"

namespace caliper_surface::service {
int lane_type() { return SOCK_STREAM; }
int receive_flags() { return 0; }
}

bool caliper_host::reopens_descriptor() { return false; }

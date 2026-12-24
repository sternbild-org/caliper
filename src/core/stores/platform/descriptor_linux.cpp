// Linux must set close-on-exec before another thread can start a child.
// The descriptor device opens the same inode with fresh status flags.
#include "core/stores/platform/descriptor_posix.h"

namespace caliper_surface::service {
int lane_type() { return SOCK_STREAM | SOCK_CLOEXEC; }
int receive_flags() { return MSG_CMSG_CLOEXEC; }
}

bool caliper_host::reopens_descriptor() { return true; }

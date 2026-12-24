// A service lane must not survive a child process launch. The host socket
// API defines the flags for both ends and for a descriptor in a message.
#pragma once

#include <sys/socket.h>

namespace caliper_surface::service {
int lane_type();
int receive_flags();
}

namespace caliper_host {
// The descriptor device can duplicate or reopen an existing file.
bool reopens_descriptor();
}

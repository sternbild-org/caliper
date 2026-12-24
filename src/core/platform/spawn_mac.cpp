// macOS 26 exports the POSIX.1-2024 spelling. Older deployments need the
// nonportable spelling even when the build SDK exports both functions.
#include "core/platform/spawn_posix.h"
#include <Availability.h>

namespace caliper::platform {
short child_descriptor_flags() { return POSIX_SPAWN_CLOEXEC_DEFAULT; }

bool add_chdir(posix_spawn_file_actions_t* actions, const std::string& dir) {
#if defined(__MAC_26_0) && __MAC_OS_X_VERSION_MIN_REQUIRED >= __MAC_26_0
    return posix_spawn_file_actions_addchdir(actions, dir.c_str()) == 0;
#else
    return posix_spawn_file_actions_addchdir_np(actions, dir.c_str()) == 0;
#endif
}
}

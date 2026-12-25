#include "app/platform/detached_posix.h"
#include "protocol/platform/paths.h"

namespace caliper_host {
int launch_detached(pid_t* pid, char** argv, posix_spawn_file_actions_t* actions, posix_spawnattr_t* attr) {
#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 34))
    // glibc 2.34 added closefrom. Keep only standard input, output and error.
    posix_spawn_file_actions_addclosefrom_np(actions, 3);
#endif
    return posix_spawnp(pid, argv[0], actions, attr, argv, caliper::platform::environment());
}
}

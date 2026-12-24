#include "app/platform/detached_posix.h"
#include "protocol/platform/paths.h"
#include "core/platform/spawn_posix.h"

namespace caliper_host {
int launch_detached(pid_t* pid, char** argv, posix_spawn_file_actions_t* actions, posix_spawnattr_t* attr) {
    short flags = 0;
    posix_spawnattr_getflags(attr, &flags);
    posix_spawnattr_setflags(attr, flags | caliper::platform::child_descriptor_flags());
    return posix_spawn(pid, argv[0], actions, attr, argv, caliper::platform::environment());
}
}

#pragma once
#include <spawn.h>

namespace caliper_host {
int launch_detached(pid_t* pid, char** argv, posix_spawn_file_actions_t* actions, posix_spawnattr_t* attr);
}

// The POSIX helper starts the child process of a detached launch. The caller sets the
// attributes that detach it.
// The caller owns the PID storage, argument vector, strings, file actions and
// attributes. The helper runs on the caller's thread. On macOS it adds
// `POSIX_SPAWN_CLOEXEC_DEFAULT` to `attr`. On Linux with glibc 2.34 or later,
// it adds an entry to `actions` to close the child's file descriptors above
// standard error.
// On success it writes the child process ID to `*pid` and returns zero.
// The caller then arranges to reap the child.
// On failure the helper returns the spawn error number.
#pragma once
#include <spawn.h>

namespace caliper_host {
int launch_detached(pid_t* pid, char** argv, posix_spawn_file_actions_t* actions, posix_spawnattr_t* attr);
}

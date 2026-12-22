// Add the child working directory to caller-owned spawn actions. A failure
// leaves the current process unchanged and prevents the caller from spawning.
#pragma once
#include <spawn.h>
#include <string>

namespace caliper::platform {
// Return the spawn flag that limits inheritance to descriptors in the file actions.
short child_descriptor_flags();
bool add_chdir(posix_spawn_file_actions_t* actions, const std::string& dir);
}

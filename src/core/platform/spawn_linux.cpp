// glibc 2.29 added the directory action. Reject a request on older hosts
// because a child in the parent working directory could run the wrong file.
#include "core/platform/spawn_posix.h"

namespace caliper::platform {
// Linux uses close-on-exec on each descriptor instead of a spawn attribute.
short child_descriptor_flags() { return 0; }

bool add_chdir(posix_spawn_file_actions_t* actions, const std::string& dir) {
#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 29))
    return posix_spawn_file_actions_addchdir_np(actions, dir.c_str()) == 0;
#else
    (void)actions;
    (void)dir;
    return false;
#endif
}
}

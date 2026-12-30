#include "compute/live/live_run_reclamation.h"

#include "compute/live/live_shm.h"

#include <unistd.h>

namespace caliper_live {

// Remove the files of a producer that died. The list runs on the frame thread, so it
// leaves them to the next call when another process has the folder lock.
void clean_session(const SessionPaths& paths) {
    const SessionDirectoryLock lock(paths.token, /*wait=*/false);
    // The owner can have changed since the first look. No new owner comes under this lock.
    if (!lock || lock_state(paths.token) != LockState::Free) return;
    remove_session_files(paths);
    unlink(paths.token.c_str());
}

// A producer makes this file under the folder lock, so an owner that is gone left it.
void clean_new_token(const std::string& path) {
    const SessionDirectoryLock lock(path, /*wait=*/false);
    if (lock) unlink(path.c_str());
}

}  // namespace caliper_live

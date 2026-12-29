// The workspace can rename a file or directory only if the destination does not exist.
#include "core/workspace/platform/handles_posix.h"
#include <cerrno>
#include <linux/fs.h>
#include <sys/syscall.h>

namespace caliper_workspace::files {

bool exclusive_rename_unsupported(int error) {
    // renameat2 returns EINVAL when the file system rejects RENAME_NOREPLACE.
    return error == EINVAL || error == ENOSYS || error == EOPNOTSUPP;
}

int rename_exclusive(int source, const char* from, int target, const char* to) {
#ifdef SYS_renameat2
    // The destination check and the rename must be one operation.
    return ::syscall(SYS_renameat2, source, from, target, to, RENAME_NOREPLACE);
#else
    errno = EOPNOTSUPP;
    return -1;
#endif
}

}

#include "protocol/platform/whole_file_posix.h"
#include <cerrno>
#include <linux/fs.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace caliper {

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

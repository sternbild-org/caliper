#include "compute/device/host/platform/backing_posix.h"
#include <cerrno>
#include <unistd.h>

namespace caliper::device::host {
int allocate_backing(int fd, off_t bytes) {
    return ftruncate(fd, bytes) == 0 ? 0 : errno;
}

// A POSIX shared memory object on the Mac needs only the common size check.
int check_live_backing(int, off_t, const struct stat&) { return 0; }
}

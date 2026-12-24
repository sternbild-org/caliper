#include "compute/device/host/platform/backing_posix.h"
#include <cerrno>
#include <fcntl.h>

namespace caliper::device::host {
int allocate_backing(int fd, off_t bytes) {
    // Reserve tmpfs pages before a write can fault with SIGBUS.
    return posix_fallocate(fd, 0, bytes);
}

int check_live_backing(int fd, off_t bytes, const struct stat& status) {
    // The live protocol fixes the length. stat counts 512-byte blocks.
    if (status.st_size != bytes || status.st_blocks < 0 || status.st_blocks < bytes / 512)
        return EINVAL;
    // The block count alone cannot rule out a hole in the extent.
    return allocate_backing(fd, bytes);
}
}

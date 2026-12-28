#include "compute/live/platform/publication.h"

#include <cerrno>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace caliper_live {

int new_segment_file() {
    // O_EXCL: no later call can give this file a name.
    return open("/dev/shm", O_TMPFILE | O_EXCL | O_RDWR | O_CLOEXEC, 0600);
}

bool token_suffix(uint32_t& suffix) {
    if (getentropy(&suffix, sizeof suffix) != 0) return false;
    suffix &= 0xffffffu;
    return true;
}

const char* program_name() {
    return program_invocation_short_name ? program_invocation_short_name : "caliper";
}

bool ProcessNamespace::read() {
    struct stat st{};
    if (stat("/proc/self/ns/pid", &st) != 0) return false;
    device_ = st.st_dev;
    inode_ = st.st_ino;
    return true;
}

bool ProcessNamespace::current() const {
    ProcessNamespace now;
    return now.read() && now.device_ == device_ && now.inode_ == inode_;
}

}  // namespace caliper_live

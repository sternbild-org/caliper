// Linux finds a live producer by the lock of its file. A process ID and a port have a meaning only in one
// start of the computer and in one network namespace, thus the file names both.
#include "support/stream_file.h"

#include <cstdint>
#include <fstream>
#include <string>
#include <sys/file.h>
#include <sys/stat.h>

namespace caliper_test {

bool own_stream_file(int fd, caliper_net::Json& record) {
    std::string boot;
    struct stat net{};
    if (!(std::ifstream("/proc/sys/kernel/random/boot_id") >> boot)) return false;
    if (::stat("/proc/thread-self/ns/net", &net) != 0 || ::flock(fd, LOCK_EX | LOCK_NB) != 0) return false;
    record.set("version", caliper_net::Json(2));
    record.set("boot_id", caliper_net::Json(boot));
    record.set("net_ns", caliper_net::Json(static_cast<std::uint64_t>(net.st_ino)));
    return true;
}

}  // namespace caliper_test

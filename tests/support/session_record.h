#pragma once
// Writes the session record of an imitated producer. Unlike a producer, it holds
// no lock on the record after the call. POSIX only.
#include "compute/live/live_shm.h"

#include <cerrno>
#include <cstring>
#include <string>

#include <fcntl.h>
#include <unistd.h>

namespace caliper_test {

inline bool write_session_file(const std::string& path, const caliper_live::SessionFile& f, std::string* why) {
    const caliper_live::SessionDirectoryLock lock(path);
    if (!lock) { if (why) *why = std::string("lock(session directory): ") + std::strerror(errno); return false; }
    const std::string tmp = caliper_live::session_temp_path(path);
    const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) { if (why) *why = "open('" + tmp + "'): " + std::strerror(errno); return false; }
    const bool ok = caliper_live::publish_session_file(path, tmp, f, fd, /*first=*/false, why);
    close(fd);
    return ok;
}

}  // namespace caliper_test

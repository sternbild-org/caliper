#include "local.h"
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

bool start_local(caliper::Session& sess) {
    caliper::LocalOptions local;
    local.write_session_file = false;
    sess.open_local(local);
    return sess.local_open() && !sess.local_session().empty() && sess.local_session_file().empty();
}

bool check_local(caliper::Session& sess) {
    // Verify the first view exists in the POSIX namespace without SDK headers.
    const auto name = "/" + sess.local_session() + "-v1";
    const int fd = shm_open(name.c_str(), O_RDONLY, 0);
    if (fd < 0) return false;
    ::close(fd);
    sess.close_local();
    return !sess.local_open() && sess.serving();
}

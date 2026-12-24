#include "agent/mcp/platform/stdio.h"
#include <cerrno>
#include <csignal>
#include <unistd.h>

namespace caliper_builder::mcp {
void prepare_stdio() {
    // A closed pipe must return an error to the server, not terminate the process.
    std::signal(SIGPIPE, SIG_IGN);
}

long write_some(int fd, const char* data, std::size_t size) {
    ssize_t n;
    do n = ::write(fd, data, size); while (n < 0 && errno == EINTR);
    return long(n);
}

long read_some(int fd, char* buffer, std::size_t size) {
    for (;;) {
        const ssize_t n = ::read(fd, buffer, size);
        if (n < 0 && errno == EINTR) continue;
        return long(n);
    }
}
}

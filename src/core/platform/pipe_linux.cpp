#include "core/platform/fd_io.h"
#include <fcntl.h>
#include <unistd.h>
namespace caliper_builder::acp::detail {
bool make_pipe(int fds[2]) {
    // Set both flags before any other thread can launch a child.
    return pipe2(fds, O_CLOEXEC) == 0;
}

// poll() on Linux reports a pipe as writable only when it has space.
IoStatus PipeWriter::write(const char* data, std::size_t size, std::size_t* written) {
    return write_once(fd_, data, size, written);
}
}

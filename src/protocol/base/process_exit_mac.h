#pragma once

#include <cerrno>
#include <sys/event.h>
#include <unistd.h>

namespace caliper {

// The owner closes the queue. It stays readable after the process exits,
// even if the kernel assigns its PID to another process.
inline int process_exit_fd(pid_t pid) {
    const int fd = kqueue();
    if (fd < 0) return -1;
    struct kevent event;
    EV_SET(&event, pid, EVFILT_PROC, EV_ADD, NOTE_EXIT, 0, nullptr);
    if (kevent(fd, &event, 1, nullptr, 0, nullptr) == 0) return fd;
    const int error = errno;
    close(fd);
    errno = error;
    return -1;
}

}  // namespace caliper

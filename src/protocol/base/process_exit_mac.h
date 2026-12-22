#pragma once

#include <cerrno>
#include <functional>
#include <memory>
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
    ::close(fd);
    errno = error;
    return -1;
}

// A frame never waits for the exit. Keep the result after the kernel
// removes the process filter. An empty function means registration failed.
inline std::function<bool()> watch_exit(pid_t pid) {
    struct Watch {
        explicit Watch(int queue) : fd(queue) {}
        ~Watch() { ::close(fd); }
        int fd;
        bool ended = false;
    };
    const int fd = process_exit_fd(pid);
    if (fd < 0) {
        if (errno == ESRCH) return [] { return true; };
        return {};
    }
    return [watch = std::make_shared<Watch>(fd)] {
        if (!watch->ended) {
            struct kevent event;
            const timespec now{};
            if (kevent(watch->fd, nullptr, 0, &event, 1, &now) == 1 && (event.fflags & NOTE_EXIT))
                watch->ended = true;
        }
        return watch->ended;
    };
}

}  // namespace caliper

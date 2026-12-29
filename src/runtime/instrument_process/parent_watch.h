// ParentWatch ends the instrument process when the parent app exits.
#pragma once

#include "core/platform/process_exit.h"
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <system_error>
#include <thread>
#include <unistd.h>

namespace caliper_surface {

// The kernel watches the app process even if an instrument blocks in frame().
// A normal return from the child wakes the watch before it releases the handles.
class ParentWatch {
public:
    explicit ParentWatch(pid_t parent) {
        if (parent <= 0 || getppid() != parent) return;
        process_ = caliper::process_exit_fd(parent);
        if (process_ < 0 || getppid() != parent) return;
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, wake_) != 0) return;
        for (const int fd : wake_)
            if (fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) return;
        try {
            worker_ = std::thread([this] {
                pollfd events[] = {{process_, POLLIN, 0}, {wake_[0], POLLIN, 0}};
                int rc;
                do { rc = poll(events, 2, -1); } while (rc < 0 && errno == EINTR);
                if (events[0].revents & (POLLIN | POLLHUP)) _exit(0);
                if (rc < 0 || !events[1].revents) _exit(1);
            });
        } catch (const std::system_error&) {
            // The child refuses startup without its parent watch.
        }
    }

    bool running() const { return worker_.joinable(); }

    ~ParentWatch() {
        if (worker_.joinable()) {
            shutdown(wake_[1], SHUT_WR);
            worker_.join();
        }
        for (const int fd : wake_)
            if (fd >= 0) close(fd);
        if (process_ >= 0) close(process_);
    }

private:
    int process_ = -1;
    int wake_[2] = {-1, -1};
    std::thread worker_;
};

}  // namespace caliper_surface

#include "core/platform/fd_io.h"


#include <cerrno>
#include <chrono>
#include <csignal>
#include <ctime>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <unistd.h>

namespace caliper_builder::acp::detail {

bool set_cloexec(int fd) {
    const int flags = fcntl(fd, F_GETFD);
    return flags >= 0 && fcntl(fd, F_SETFD, flags | FD_CLOEXEC) == 0;
}

bool set_nonblocking(int fd) {
    const int flags = fcntl(fd, F_GETFL);
    return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

void set_nosigpipe(int fd) {
#ifdef F_SETNOSIGPIPE
    (void)fcntl(fd, F_SETNOSIGPIPE, 1);
#else
    (void)fd;
#endif
}


namespace {

// Waits for `p.events` and sets `p.revents`. Returns 1 when ready, 0 on
// timeout, -1 on error. A signal does not end a wait with no time limit.
int wait_fd(pollfd& p, int timeout_ms) {
    int r;
    do r = poll(&p, 1, timeout_ms < 0 ? -1 : timeout_ms);
    while (r < 0 && errno == EINTR && timeout_ms < 0);
    if (r < 0) return errno == EINTR ? 0 : -1;
    return r == 0 ? 0 : 1;
}

// Lets the writes to `fd` wait in the kernel while it exists.
class BlockingWrites {
public:
    explicit BlockingWrites(int fd) : fd_(fd), flags_(fcntl(fd, F_GETFL)) {
        set_ = flags_ >= 0 && fcntl(fd_, F_SETFL, flags_ & ~O_NONBLOCK) == 0;
    }
    ~BlockingWrites() {
        if (set_) (void)fcntl(fd_, F_SETFL, flags_);
    }
    BlockingWrites(const BlockingWrites&) = delete;
    BlockingWrites& operator=(const BlockingWrites&) = delete;
    explicit operator bool() const { return set_; }

private:
    int fd_;
    int flags_;
    bool set_ = false;
};

ssize_t write_without_sigpipe(int fd, const char* data, std::size_t size) {
#ifdef F_SETNOSIGPIPE
    // set_nosigpipe() was applied to the descriptor when it was made.
    return write(fd, data, size);
#else
    // Block SIGPIPE in this thread for the write and swallow the one it raises.
    sigset_t pipe_set;
    sigset_t old_set;
    sigset_t pending;
    sigemptyset(&pipe_set);
    sigaddset(&pipe_set, SIGPIPE);
    sigpending(&pending);
    const bool was_pending = sigismember(&pending, SIGPIPE) == 1;
    pthread_sigmask(SIG_BLOCK, &pipe_set, &old_set);
    const ssize_t n = write(fd, data, size);
    const int saved = errno;
    if (n < 0 && saved == EPIPE && !was_pending) {
        timespec zero{0, 0};
        sigtimedwait(&pipe_set, nullptr, &zero);
    }
    pthread_sigmask(SIG_SETMASK, &old_set, nullptr);
    errno = saved;
    return n;
#endif
}

// A write with no time limit waits in write() and not in poll(). A new pipe on
// macOS has 512 bytes and does not grow while the pipes of the system hold
// 16 MB, but poll() calculates with at least 16 KiB (bsd/kern/sys_pipe.c of
// xnu). Thus poll() can report space that a full pipe does not have, and a
// write that does not wait fails with EAGAIN.
IoStatus write_fd_waiting(int fd, const char* data, std::size_t size, std::size_t* written) {
    const BlockingWrites blocking(fd);
    if (!blocking) return IoStatus::error;
    ssize_t n;
    do n = write_without_sigpipe(fd, data, size);
    while (n < 0 && errno == EINTR);
    if (n > 0) {
        *written = static_cast<std::size_t>(n);
        return IoStatus::ok;
    }
    return n < 0 && errno == EPIPE ? IoStatus::eof : IoStatus::error;
}

}  // namespace

PipeWriter::~PipeWriter() {
    if (reader_ >= 0) close(reader_);
}

pollfd PipeWriter::entry() const {
    return waits_for_reader_ ? pollfd{reader_, POLLIN, 0} : pollfd{fd_, POLLOUT, 0};
}

IoStatus write_once(int fd, const char* data, std::size_t size, std::size_t* written) {
    *written = 0;
    const ssize_t n = write_without_sigpipe(fd, data, size);
    if (n > 0) {
        *written = static_cast<std::size_t>(n);
        return IoStatus::ok;
    }
    if (n < 0 && errno == EPIPE) return IoStatus::eof;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return IoStatus::timeout;
    return IoStatus::error;
}

IoStatus read_fd(int fd, char* buffer, std::size_t capacity, std::size_t* got, int timeout_ms) {
    *got = 0;
    if (fd < 0 || capacity == 0) return IoStatus::error;
    pollfd entry{fd, POLLIN, 0};
    const int ready = wait_fd(entry, timeout_ms);
    if (ready < 0) return IoStatus::error;
    if (ready == 0) return IoStatus::timeout;
    const ssize_t n = read(fd, buffer, capacity);
    if (n > 0) {
        *got = static_cast<std::size_t>(n);
        return IoStatus::ok;
    }
    if (n == 0) return IoStatus::eof;
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return IoStatus::timeout;
    return IoStatus::error;
}

IoStatus write_fd(int fd, const char* data, std::size_t size, std::size_t* written, int timeout_ms) {
    *written = 0;
    if (fd < 0) return IoStatus::error;
    if (size == 0) return IoStatus::ok;
    if (timeout_ms < 0) return write_fd_waiting(fd, data, size, written);
    using clock = std::chrono::steady_clock;
    const auto deadline = clock::now() + std::chrono::milliseconds(timeout_ms);
    PipeWriter writer(fd);
    for (;;) {
        pollfd entry = writer.entry();
        const int ready = wait_fd(entry, timeout_ms);
        if (ready < 0) return IoStatus::error;
        if (ready == 0) return IoStatus::timeout;
        if ((entry.revents & (POLLERR | POLLHUP)) != 0 && (entry.revents & entry.events) == 0) return IoStatus::eof;
        const IoStatus status = writer.write(data, size, written);
        if (status != IoStatus::timeout || !writer.waits_for_reader()) return status;
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(deadline - clock::now()).count();
        timeout_ms = left > 0 ? static_cast<int>(left) : 0;
    }
}

IoStatus write_fd_all(int fd, const char* data, std::size_t size, int timeout_ms) {
    std::size_t done = 0;
    while (done < size) {
        std::size_t n = 0;
        const IoStatus st = write_fd(fd, data + done, size - done, &n, timeout_ms);
        if (st != IoStatus::ok) return st;
        done += n;
    }
    return IoStatus::ok;
}

}  // namespace caliper_builder::acp::detail

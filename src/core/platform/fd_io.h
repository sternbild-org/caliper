#pragma once
// Internal to the acp module: reads and writes on POSIX file descriptors with
// a timeout, shared by Process and the pipe channels. A write never raises
// SIGPIPE; a closed reader shows as IoStatus::eof.

#include <core/platform/subprocess.h>

#include <cstddef>

#include <poll.h>

namespace caliper_builder::acp::detail {

// Marks a descriptor close-on-exec and, for the parent's ends of the pipes,
// non-blocking. Returns false on failure.
bool set_cloexec(int fd);
bool set_nonblocking(int fd);
// On platforms that support it, turns SIGPIPE off for writes to `fd`.
void set_nosigpipe(int fd);
// Creates a pipe whose two ends are close-on-exec. Returns false on failure.
bool make_pipe(int fds[2]);

// Writes to a pipe for a loop that waits in poll(). poll() on macOS can report
// space that a full pipe does not have (write_fd_waiting in fd_io_posix.cpp).
// After a refused write, entry() thus names an event that only the reader causes.
class PipeWriter {
public:
    explicit PipeWriter(int fd) : fd_(fd) {}
    ~PipeWriter();
    PipeWriter(const PipeWriter&) = delete;
    PipeWriter& operator=(const PipeWriter&) = delete;

    // The entry for poll(). Each event of it is a reason to call write().
    pollfd entry() const;
    // Writes without a wait. The result is IoStatus::timeout when the pipe is full.
    IoStatus write(const char* data, std::size_t size, std::size_t* written);
    bool waits_for_reader() const { return waits_for_reader_; }

private:
    int fd_;
    int reader_ = -1;   // macOS: the kqueue with the event of the reader
    bool waits_for_reader_ = false;
};

// One write() call without SIGPIPE. IoStatus::timeout means that a descriptor that does not wait has no space.
IoStatus write_once(int fd, const char* data, std::size_t size, std::size_t* written);

IoStatus read_fd(int fd, char* buffer, std::size_t capacity, std::size_t* got, int timeout_ms);
IoStatus write_fd(int fd, const char* data, std::size_t size, std::size_t* written, int timeout_ms);
IoStatus write_fd_all(int fd, const char* data, std::size_t size, int timeout_ms);

}  // namespace caliper_builder::acp::detail

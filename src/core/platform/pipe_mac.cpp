#include "core/platform/fd_io.h"
#include <cstdint>
#include <ctime>
#include <fcntl.h>
#include <sys/event.h>
#include <unistd.h>
namespace caliper_builder::acp::detail {
bool make_pipe(int fds[2]) {
    if (pipe(fds) != 0) return false;
    if (!set_cloexec(fds[0]) || !set_cloexec(fds[1])) {
        close(fds[0]);
        close(fds[1]);
        return false;
    }
    return true;
}

// poll() and EVFILT_WRITE calculate the free space in the same way, and a full
// pipe can thus have free space for both. Only a read makes more of it. The
// event waits for more free space than before a refused write. An event with
// EV_CLEAR does not help, because the kernel also posts it for a refused write.
IoStatus PipeWriter::write(const char* data, std::size_t size, std::size_t* written) {
    waits_for_reader_ = false;
    IoStatus status = write_once(fd_, data, size, written);
    if (status != IoStatus::timeout) return status;

    if (reader_ < 0) reader_ = kqueue();
    struct kevent event;
    const auto ask = [&](unsigned flags, std::intptr_t least) {
        const timespec now{};
        EV_SET(&event, fd_, EVFILT_WRITE, EV_ADD, flags, least, nullptr);
        const int events = kevent(reader_, &event, 1, &event, 1, &now);
        return events > 0 && (event.flags & EV_ERROR) != 0 ? -1 : events;
    };
    // Each repetition follows a read, because a pipe with an event for the mark has more space than before.
    for (;;) {
        const int writable = ask(0, 0);
        if (writable <= 0) return writable < 0 ? IoStatus::error : IoStatus::timeout;   // 0: poll() waits too
        const std::intptr_t before = event.data;
        // The reader can act before the kernel gives the free space. This write comes later, thus no read is missed.
        status = write_once(fd_, data, size, written);
        if (status != IoStatus::timeout) return status;
        const int more = ask(NOTE_LOWAT, before + 1);
        if (more < 0) return IoStatus::error;
        if (more == 0) {
            waits_for_reader_ = true;
            return IoStatus::timeout;
        }
    }
}
}

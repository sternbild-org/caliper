// process_fd.h: a descriptor that belongs to one process and never to its fork child.
//
// A fork child shares the parent's open file descriptions, and thus its locks and
// its connections. O_CLOEXEC releases them on exec. For a child that does not exec,
// a fork handler closes each registered descriptor in the child. The parent's
// description, and thus its lock or its connection, stays in place.
#pragma once

#include <algorithm>
#include <cerrno>
#include <mutex>
#include <utility>
#include <vector>

#include <pthread.h>
#include <unistd.h>

namespace caliper_live {

// The registry has one mutex, and the fork prepare handler holds it across the
// fork. Each open, transfer and close changes the descriptor and the registry
// inside one hold of the mutex. A fork in another thread thus sees each descriptor
// either registered or closed, and the child handler closes all that it sees.
class ProcessFd {
public:
    ProcessFd() {
        static std::once_flag once;
        std::call_once(once, [] { pthread_atfork(prepare, parent, child); });
        std::lock_guard<std::mutex> lk(mu());
        all().push_back(this);
    }
    template <typename Opener> explicit ProcessFd(Opener&& opener) : ProcessFd() { open(opener); }
    ProcessFd(const ProcessFd&) = delete;
    ProcessFd& operator=(const ProcessFd&) = delete;
    ~ProcessFd() {
        std::lock_guard<std::mutex> lk(mu());
        shut();
        auto& v = all();
        for (size_t i = 0; i < v.size(); ++i)
            if (v[i] == this) { v[i] = v.back(); v.pop_back(); break; }
    }

    int get() const { return fd_; }
    explicit operator bool() const { return fd_ >= 0; }
    // Hold the result of opener(). errno is that of opener(). The opener must not wait,
    // because a fork in another thread waits for it.
    template <typename Opener> void open(Opener&& opener) {
        int error;
        {
            std::lock_guard<std::mutex> lk(mu());
            shut();
            enroll();
            const int fd = opener();
            error = errno;
            if (window()) window()();
            fd_ = fd;
        }
        errno = error;
    }
    void take(ProcessFd& from) {
        std::lock_guard<std::mutex> lk(mu());
        shut();
        enroll();
        fd_ = std::exchange(from.fd_, -1);
    }
    void close() {
        std::lock_guard<std::mutex> lk(mu());
        shut();
    }

    // For the test only: a function that runs inside the open interval and
    // inside the close interval, while the registry mutex is held.
    static void (*&window())() { static void (*hook)() = nullptr; return hook; }

private:
    void shut() {
        if (fd_ < 0) return;
        if (window()) window()();
        ::close(fd_);
        fd_ = -1;
    }
    void enroll() {
        auto& v = all();
        if (std::find(v.begin(), v.end(), this) == v.end()) v.push_back(this);
    }
    static std::mutex& mu() { static std::mutex m; return m; }
    static std::vector<ProcessFd*>& all() { static std::vector<ProcessFd*> v; return v; }
    static void prepare() { mu().lock(); }
    static void parent() { mu().unlock(); }
    static void child() {
        for (ProcessFd* fd : all())
            if (fd->fd_ >= 0) { ::close(fd->fd_); fd->fd_ = -1; }
        // An object on the stack of another thread has no owner in the child,
        // so no entry stays. An object that opens again enrolls again.
        all().clear();
        mu().unlock();
    }
    int fd_ = -1;
};

}  // namespace caliper_live

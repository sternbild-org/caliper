#pragma once
// A child process for the process-level tests (CLI and application API):
// started with posix_spawn, its standard output and error read through one
// pipe and optional standard input from a second pipe. A child that still
// runs when the test ends gets a request to end (end_child). A limit on the size
// of the files that the test process writes stands for a full disk. POSIX only.
#include <cerrno>
#include <optional>
#include <string>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;

// SIGSTOP follows a child's flush. Exit also ends the wait, and WNOWAIT
// leaves the exit status for the process owner.
inline bool wait_for_child_stop(pid_t pid) {
    siginfo_t info{};
    return ::waitid(P_PID, pid, &info, WSTOPPED | WEXITED | WNOWAIT) == 0 &&
           info.si_code == CLD_STOPPED && info.si_status == SIGSTOP;
}

namespace caliper_test {

// A named pipe that a child reads. The test holds both ends, thus neither side waits to open it. The destructor
// opens the gate, thus a child that waits there ends when a check fails.
class Gate {
public:
    explicit Gate(const std::string& path) {
        ::unlink(path.c_str());
        if (::mkfifo(path.c_str(), 0600) == 0) fd_ = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
    }
    ~Gate() {
        open();
        ::close(fd_);
    }
    Gate(const Gate&) = delete;
    Gate& operator=(const Gate&) = delete;
    bool open() { return ::write(fd_, "\n", 1) == 1; }

private:
    int fd_ = -1;
};

// Every child of this process ended, and its owner collected its status.
inline bool no_child() {
    siginfo_t info{};
    return ::waitid(P_ALL, 0, &info, WEXITED | WNOHANG | WNOWAIT) != 0 && errno == ECHILD;
}

// While it lives, a write of this process past `bytes` of a file fails, as it fails on a full disk.
// A stream holds a small text until its close, thus the error comes there.
class FileSizeLimit {
public:
    explicit FileSizeLimit(rlim_t bytes) : handler_(::signal(SIGXFSZ, SIG_IGN)) {
        ::getrlimit(RLIMIT_FSIZE, &old_);
        rlimit low = old_;
        low.rlim_cur = bytes;
        ::setrlimit(RLIMIT_FSIZE, &low);
    }
    ~FileSizeLimit() {
        ::setrlimit(RLIMIT_FSIZE, &old_);
        ::signal(SIGXFSZ, handler_);
    }
    FileSizeLimit(const FileSizeLimit&) = delete;
    FileSizeLimit& operator=(const FileSizeLimit&) = delete;

private:
    rlimit old_{};
    void (*handler_)(int);
};

// Ends a child of this process. It asks with SIGTERM and waits for the exit, thus the child
// closes its windows and removes its shared memory. The wait has no limit: the long-test notice
// (test_notice.h) names a test that waits long. The caller reaps the child. `output` is the read
// end of the output of the child: the wait empties it, because a full pipe stops a child before
// its exit.
inline void end_child(pid_t pid, int output = -1) {
    siginfo_t info{};
    // Without this child, its id can belong to another process.
    if (::waitid(P_PID, pid, &info, WEXITED | WNOHANG | WNOWAIT) != 0) return;
    const pid_t target = ::getpgid(pid) == pid ? -pid : pid;   // a leader and its process group
    ::kill(target, SIGTERM);
    ::kill(target, SIGCONT);   // a stopped process handles SIGTERM only after it continues
    pollfd event{output, POLLIN, 0};
    while (event.fd >= 0) {
        info = {};
        // WNOWAIT leaves the exit status for the caller.
        if (::waitid(P_PID, pid, &info, WEXITED | WNOHANG | WNOWAIT) != 0 || info.si_pid == pid) return;
        char discard[4096];
        if (::poll(&event, 1, 10) > 0 && ::read(output, discard, sizeof discard) == 0) event.fd = -1;
    }
    while (::waitid(P_PID, pid, &info, WEXITED | WNOWAIT) != 0 && errno == EINTR) {}
}

// The same for a process of src/core/platform/subprocess.h. Its terminate() sends SIGKILL after
// a grace time, thus a test does not call it. The caller reads the output of a child that can
// fill its pipe.
template <class Process>
auto end_process(Process& process) {
    decltype(process.terminate(0)) status;
    process.close_stdin();
    if (!process.try_wait(&status)) {
        end_child(static_cast<pid_t>(process.pid()));
        process.wait_for(-1, &status);
    }
    return status;
}

// Reads one line of a process that keeps running, without its newline. macOS does not always report
// the end of the file to the reader of a named pipe after the writer closes it, thus the newline
// ends the read. The end of the file also ends it: a writer that exits early gives a short line.
inline std::string read_line(int input) {
    std::string line;
    char c = 0;
    for (;;) {
        const ssize_t n = ::read(input, &c, 1);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0 || c == '\n') return line;
        line += c;
    }
}

// The same for the named pipe at `path`: opens it, reads one line and closes it.
inline std::string read_line(const std::string& path) {
    const int input = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (input < 0) return {};
    std::string line = read_line(input);
    ::close(input);
    return line;
}

}  // namespace caliper_test

struct Proc {
    pid_t pid = -1;
    int out = -1;
    std::string text;
    bool eof = false;   // the child and every process that inherited the pipe closed it
    int status = -1;

    bool start(const std::string& exe, const std::vector<std::string>& args, const std::vector<std::string>& env_add,
               const std::optional<std::string>& input = std::nullopt) {
        int in[2];
        if (input) {
            if (::pipe(in) != 0) return false;
            // Fill the pipe before spawning. Large fixtures fail instead of blocking.
            const bool ready = input->empty() ||
                (::fcntl(in[1], F_SETFL, O_NONBLOCK) == 0 &&
                 ::write(in[1], input->data(), input->size()) == static_cast<ssize_t>(input->size()));
            ::close(in[1]);
            if (!ready) {
                ::close(in[0]);
                return false;
            }
        }
        int fds[2];
        if (::pipe(fds) != 0) {
            if (input) ::close(in[0]);
            return false;
        }
        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_init(&fa);
        posix_spawn_file_actions_adddup2(&fa, fds[1], 1);
        posix_spawn_file_actions_adddup2(&fa, fds[1], 2);
        posix_spawn_file_actions_addclose(&fa, fds[0]);
        if (input) {
            posix_spawn_file_actions_adddup2(&fa, in[0], STDIN_FILENO);
            if (in[0] != STDIN_FILENO) posix_spawn_file_actions_addclose(&fa, in[0]);
        }
        std::vector<std::string> argv_s = {exe};
        argv_s.insert(argv_s.end(), args.begin(), args.end());
        std::vector<char*> argv;
        for (auto& a : argv_s) argv.push_back(a.data());
        argv.push_back(nullptr);
        // The test's own environment, with each variable of env_add in place
        // of an inherited one of the same name (ctest sets CALIPER_DATA_DIR
        // for every entry, and a child's own folder must win over it).
        std::vector<std::string> env_s;
        auto name_of = [](const std::string& kv) { return kv.substr(0, kv.find('=')); };
        for (char** e = environ; *e; ++e) {
            const std::string kv(*e);
            bool replaced = false;
            for (const auto& a : env_add)
                if (name_of(a) == name_of(kv)) replaced = true;
            if (!replaced) env_s.push_back(kv);
        }
        env_s.insert(env_s.end(), env_add.begin(), env_add.end());
        std::vector<char*> envp;
        for (auto& e : env_s) envp.push_back(e.data());
        envp.push_back(nullptr);
        const int rc = posix_spawn(&pid, exe.c_str(), &fa, nullptr, argv.data(), envp.data());
        posix_spawn_file_actions_destroy(&fa);
        if (input) ::close(in[0]);
        ::close(fds[1]);
        out = fds[0];
        ::fcntl(out, F_SETFL, ::fcntl(out, F_GETFL) | O_NONBLOCK);
        return rc == 0;
    }
    // Reads what the child wrote, waiting up to `ms` for the first byte: a poll slice of the
    // waits below. Sets `eof` when every writer of the pipe closed it.
    void read_some(int ms) {
        if (out < 0 || eof) return;
        pollfd p{out, POLLIN, 0};
        if (::poll(&p, 1, ms) <= 0) return;
        char buf[4096];
        for (;;) {
            const ssize_t r = ::read(out, buf, sizeof buf);
            if (r > 0) {
                text.append(buf, (size_t)r);
                continue;
            }
            if (r == 0) eof = true;
            break;   // no more data now, or an error
        }
    }
    // True once the child exited. Reaps it without waiting; `status` then holds its wait status.
    // After the reap `pid` is -1: send signals through stop(), never with ::kill(pid, ...).
    bool exited() {
        if (pid > 0) {
            const pid_t r = ::waitpid(pid, &status, WNOHANG);
            if (r == pid || (r < 0 && errno == ECHILD)) pid = -1;
        }
        return pid <= 0;
    }
    // Sends `sig` to the child while it runs. False when the child already exited: only this
    // Proc reaps its child, thus the pid cannot belong to another process yet.
    bool stop(int sig = SIGTERM) {
        if (exited()) return false;
        return ::kill(pid, sig) == 0;
    }
    // Reads until the output holds `needle`. False when the child closed its output or exited
    // first: then the needle can no longer come. A wait that does not end gets the test notice.
    bool read_until(const std::string& needle) {
        while (text.find(needle) == std::string::npos) {
            if (eof || exited()) {
                read_some(0);
                return text.find(needle) != std::string::npos;
            }
            read_some(20);
        }
        return true;
    }
    // Waits until the child exits and returns its exit code, or -1 when a signal ended it.
    int wait() {
        while (!exited()) {
            if (eof) {   // no more output: wait for the exit itself
                const pid_t r = ::waitpid(pid, &status, 0);
                if (r == pid || (r < 0 && errno != EINTR)) pid = -1;
                continue;
            }
            read_some(10);
        }
        read_some(0);
        return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }
    ~Proc() {
        if (pid > 0) {
            caliper_test::end_child(pid, out);
            ::waitpid(pid, &status, 0);
        }
        if (out >= 0) ::close(out);
    }
};

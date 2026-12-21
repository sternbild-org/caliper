// The child process on POSIX (child_process.h): posix_spawn with the output
// file (mode 0600, never through a link) or pipe as stdout and stderr, /dev/null as
// stdin, a process group of its own and the default handlers of the common
// signals. A signal goes to the child's whole process group.
#include "protocol/limits.gen.h"
#include "core/platform/child_process.h"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <thread>

#include <fcntl.h>
#include <spawn.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <crt_externs.h>
#define CALIPER_ENVIRON (*_NSGetEnviron())
#else
extern char** environ;
#define CALIPER_ENVIRON environ
#endif

namespace caliper_runner {

namespace {

// Asks posix_spawn to change the child's working folder. POSIX.1-2024 names
// the call posix_spawn_file_actions_addchdir; older systems have the _np form.
bool add_chdir(posix_spawn_file_actions_t* actions, const std::string& dir) {
#if defined(__APPLE__) || (defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 29)))
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif
    return posix_spawn_file_actions_addchdir_np(actions, dir.c_str()) == 0;
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
#else
    (void)actions;
    (void)dir;
    return false;
#endif
}

class PosixChild final : public ChildProcess {
public:
    PosixChild(pid_t pid, int reader) : pid_(pid), reader_(reader) {}
    ~PosixChild() override { if (reader_ >= 0) ::close(reader_); }

    std::string read_output() override {
        // Only this reader consumes the snapshot. A continuous writer cannot
        // keep the runner in a drain loop or delay the other runs.
        if (reader_ < 0) return {};
        std::string data;
        int available = 0;
        if (::ioctl(reader_, FIONREAD, &available) == 0 && available > 0) {
            data.resize(static_cast<std::size_t>(available));
            const auto n = ::read(reader_, data.data(), data.size());
            data.resize(n > 0 ? static_cast<std::size_t>(n) : 0);
        }
        // The run table retains ended runs. Release the pipe at the final read.
        if (ended_) ::close(std::exchange(reader_, -1));
        return data;
    }

    std::int64_t pid() const override { return pid_; }

    bool poll(std::int64_t* exit_code) override { return collect(exit_code, WNOHANG); }

    bool collect(std::int64_t* exit_code, int flags) {
        if (ended_) {
            *exit_code = code_;
            return true;
        }
        int status = 0;
        pid_t r;
        do {
            r = ::waitpid(pid_, &status, flags);
        } while (r < 0 && errno == EINTR);
        if (r == 0) return false;
        if (r == pid_) {
            code_ = WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? -WTERMSIG(status) : -1;
        } else {
            code_ = -1;   // ECHILD: someone else reaped it; the code is lost
        }
        ended_ = true;
        *exit_code = code_;
        return true;
    }

    void terminate() override { signal(SIGTERM); }
    void kill() override { signal(SIGKILL); }

    bool wait(int timeout_ms, std::int64_t* exit_code) override {
        if (timeout_ms < 0) return collect(exit_code, 0);
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        for (;;) {
            if (poll(exit_code)) return true;
            if (std::chrono::steady_clock::now() >= until) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(caliper_limits::kChildExitPollMs));
        }
    }

private:
    void signal(int sig) {
        std::int64_t code = 0;
        // The id is still this child's, and the group's: it has not been
        // reaped. The group holds the processes that the child started, such
        // as the interpreter behind a launcher, unless one left it.
        if (!poll(&code) && ::kill(-pid_, sig) != 0) ::kill(pid_, sig);
    }

    pid_t pid_;
    int reader_;
    bool ended_ = false;
    std::int64_t code_ = 0;
};

}  // namespace

std::vector<std::pair<std::string, std::string>> current_environment() {
    std::vector<std::pair<std::string, std::string>> out;
    for (char** e = CALIPER_ENVIRON; e && *e; ++e) {
        const std::string kv(*e);
        const std::size_t eq = kv.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        out.emplace_back(kv.substr(0, eq), kv.substr(eq + 1));
    }
    return out;
}

std::int64_t current_process_id() { return static_cast<std::int64_t>(::getpid()); }

std::unique_ptr<ChildProcess> start_child(const ChildSpec& spec, std::string* error) {
    auto failed = [&](const std::string& why) -> std::unique_ptr<ChildProcess> {
        if (error) *error = "The program " + spec.program + " could not start: " + why;
        return nullptr;
    };
    if (spec.program.empty()) return failed("no program was named.");

    int output[2] = {-1, -1};   // POSIX pipe read and write ends
    if (spec.pipe_output) {
        if (::pipe(output) != 0) return failed(std::strerror(errno));
        // Other children must not keep a writer alive.
        if (::fcntl(output[0], F_SETFD, FD_CLOEXEC) || ::fcntl(output[1], F_SETFD, FD_CLOEXEC)) {
            ::close(output[0]);
            ::close(output[1]);
            return failed("the output pipe could not be isolated.");
        }
    }
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attr;
    posix_spawn_file_actions_init(&actions);
    posix_spawnattr_init(&attr);
    const int input_rc = spec.input_fd < 0
        ? posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0)
        : posix_spawn_file_actions_adddup2(&actions, spec.input_fd, STDIN_FILENO);
    // Direct output is private to the owner and must never follow a link.
    const int output_rc = spec.pipe_output
        ? posix_spawn_file_actions_adddup2(&actions, output[1], STDOUT_FILENO)
        : posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, spec.output.empty() ? "/dev/null" : spec.output.c_str(),
                                           O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW, S_IRUSR | S_IWUSR);
    const int error_rc = posix_spawn_file_actions_adddup2(
        &actions, spec.inherit_stderr ? STDERR_FILENO : STDOUT_FILENO, STDERR_FILENO);
    const bool chdir_ok = spec.cwd.empty() || add_chdir(&actions, spec.cwd);

    short flags = POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETPGROUP;
#ifdef POSIX_SPAWN_CLOEXEC_DEFAULT
    flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;   // only stdin, stdout and stderr reach the child
#endif
    posix_spawnattr_setflags(&attr, flags);
    posix_spawnattr_setpgroup(&attr, 0);
    sigset_t empty_set;
    sigemptyset(&empty_set);
    posix_spawnattr_setsigmask(&attr, &empty_set);
    sigset_t defaults;
    sigemptyset(&defaults);
    for (int sig : {SIGPIPE, SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGCHLD}) sigaddset(&defaults, sig);
    posix_spawnattr_setsigdefault(&attr, &defaults);

    std::vector<std::string> argv_s{spec.program};
    argv_s.insert(argv_s.end(), spec.args.begin(), spec.args.end());
    std::vector<char*> argv;
    for (auto& a : argv_s) argv.push_back(a.data());
    argv.push_back(nullptr);
    std::vector<std::string> env_s;
    for (const auto& kv : spec.env) env_s.push_back(kv.first + "=" + kv.second);
    std::vector<char*> envp;
    for (auto& v : env_s) envp.push_back(v.data());
    envp.push_back(nullptr);

    pid_t pid = -1;
    int rc = input_rc ? input_rc : output_rc ? output_rc : error_rc;
    const bool refused = chdir_ok && rc == 0 && spec.check_program && !spec.check_program();
    if (chdir_ok && rc == 0 && !refused)
        rc = ::posix_spawn(&pid, spec.program.c_str(), &actions, &attr, argv.data(), envp.data());
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attr);
    if (spec.pipe_output) {
        ::close(output[1]);
        if (!chdir_ok || refused || rc != 0) ::close(output[0]);
    }
    if (!chdir_ok) return failed("this platform cannot start a child in another working folder.");
    if (refused) return failed("the reviewed program changed.");
    if (rc != 0) return failed(std::string(std::strerror(rc)) + ".");
    return std::make_unique<PosixChild>(pid, output[0]);
}

}  // namespace caliper_runner

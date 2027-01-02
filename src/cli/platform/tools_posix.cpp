#include "cli/cli.h"
#include "cli/platform/tools.h"
#include "core/platform/spawn_posix.h"
#include "core/platform/stop_group.h"
#include "protocol/platform/paths.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

namespace caliper_host {
bool prepare_tool_processes() {
    // Linux discards child status if the CLI inherits SIG_IGN for SIGCHLD.
    struct sigaction action {};
    action.sa_handler = SIG_DFL;
    sigemptyset(&action.sa_mask);
    return ::sigaction(SIGCHLD, &action, nullptr) == 0;
}

bool input_is_terminal() { return ::isatty(STDIN_FILENO) != 0; }


namespace fs = std::filesystem;

namespace {
constexpr int kGitProbeTimeoutMs = 10000;
constexpr size_t kMaxProbeOutputBytes = 256u * 1024u;
constexpr int kProbeTimeoutMs = 10000;

struct ScopedFd {
    int fd = -1;
    explicit ScopedFd(int f = -1) : fd(f) {}
    ~ScopedFd() { reset(); }
    ScopedFd(const ScopedFd&) = delete;
    ScopedFd& operator=(const ScopedFd&) = delete;
    void reset(int next = -1) {
        if (fd >= 0) ::close(fd);
        fd = next;
    }
};

bool set_cloexec(int fd) { return fd >= 0 && ::fcntl(fd, F_SETFD, FD_CLOEXEC) == 0; }

bool set_nonblock(int fd) {
    if (fd < 0) return false;
    const int flags = ::fcntl(fd, F_GETFL, 0);
    return flags >= 0 && ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

bool move_above_stdio(ScopedFd& fd) {
    if (fd.fd < 0 || fd.fd >= 3) return true;
    const int duped = ::fcntl(fd.fd, F_DUPFD_CLOEXEC, 3);
    if (duped < 0) return false;
    fd.reset(duped);
    return true;
}

std::vector<std::string> build_child_env(const std::vector<std::pair<std::string, std::string>>& overrides,
                                         const std::set<std::string>& unset_keys) {
    std::set<std::string> replaced;
    for (const auto& kv : overrides) replaced.insert(kv.first);

    std::vector<std::string> env_storage;
    if (char** raw_env = caliper::platform::environment()) {
        for (char** e = raw_env; *e; ++e) {
            const std::string entry(*e);
            const size_t eq = entry.find('=');
            const std::string key = eq == std::string::npos ? entry : entry.substr(0, eq);
            if (unset_keys.count(key) > 0 || replaced.count(key) > 0) continue;
            env_storage.push_back(entry);
        }
    }
    for (const auto& kv : overrides) {
        env_storage.push_back(kv.first + "=" + kv.second);
    }
    return env_storage;
}

// Runs a short probe process (such as `git rev-parse HEAD`) with a timeout and captures stdout.
class PosixTools final : public ToolRunner {
public:
    int build(const std::vector<std::string>& args, std::ostream& out, std::string* text) const override;
    bool probe_python(const std::string& python, const std::vector<std::string>& modules,
                      std::string* output) const override;
    int run_uv(const std::vector<std::string>& args, const std::string& runtime_dir,
               const char* action, std::ostream& out, std::ostream& err) const override;
    bool capture(const std::vector<std::string>& args, const std::set<std::string>& unset,
                 std::string* output) const override;
    int run_demo_tool(const std::vector<std::string>& args, const std::string& cwd,
                      const std::vector<std::pair<std::string, std::string>>& overrides,
                      const std::set<std::string>& unset, const DemoInstallOptions& options,
                      std::ostream& out, std::ostream& err, std::string* output) const override;
};

bool wait_for_tool(pid_t pid, int& status) {
    pid_t result;
    do {
        result = ::waitpid(pid, &status, 0);
    } while (result < 0 && errno == EINTR);
    return result == pid;
}

// Copy both output streams to `out` and *text. A missing status fails the
// step with 1 because the caller takes a negative result for a launch failure.
int PosixTools::build(const std::vector<std::string>& args, std::ostream& out, std::string* text) const {
    text->clear();
    int fds[2];
    if (::pipe(fds) != 0) return -1;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, fds[1], 1);
    posix_spawn_file_actions_adddup2(&fa, fds[1], 2);
    posix_spawn_file_actions_addclose(&fa, fds[0]);
    std::vector<std::string> copy = args;
    std::vector<char*> argv;
    for (std::string& a : copy) argv.push_back(a.data());
    argv.push_back(nullptr);
    pid_t pid = -1;
    const int rc = posix_spawn(&pid, argv[0], &fa, nullptr, argv.data(), caliper::platform::environment());
    posix_spawn_file_actions_destroy(&fa);
    ::close(fds[1]);
    if (rc != 0) {
        ::close(fds[0]);
        return -1;
    }
    char buf[8192];
    for (;;) {
        const ssize_t n = ::read(fds[0], buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        text->append(buf, (size_t)n);
        out.write(buf, n);
        out.flush();
    }
    ::close(fds[0]);
    int status = 0;
    if (!wait_for_tool(pid, status)) return 1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

bool PosixTools::probe_python(const std::string& python_exe,
                      const std::vector<std::string>& modules,
                      std::string* output) const {
    output->clear();

    static const char kProbeCode[] =
        "import importlib.util, json, sys\n"
        "def _has(m):\n"
        "    try:\n"
        "        if importlib.util.find_spec(m) is not None: return True\n"
        "    except Exception:\n"
        "        pass\n"
        "    try:\n"
        "        parent, attr = m.rsplit('.', 1)\n"
        "        return hasattr(importlib.import_module(parent), attr)\n"
        "    except Exception:\n"
        "        return False\n"
        "print(json.dumps({m: _has(m) for m in sys.argv[1:]}))\n";

    std::vector<std::string> args;
    args.reserve(4 + modules.size());
    args.push_back(python_exe);
    args.push_back("-I");
    args.push_back("-c");
    args.push_back(kProbeCode);
    for (const std::string& m : modules) args.push_back(m);

    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    for (std::string& a : args) argv.push_back(a.data());
    argv.push_back(nullptr);

    int pipe_fds[2] = {-1, -1};
    if (::pipe(pipe_fds) != 0) return false;
    ScopedFd read_fd(pipe_fds[0]);
    ScopedFd write_fd(pipe_fds[1]);
    if (!set_cloexec(read_fd.fd) || !set_cloexec(write_fd.fd) ||
        !move_above_stdio(write_fd) || !set_nonblock(read_fd.fd)) {
        return false;
    }

    posix_spawn_file_actions_t actions;
    if (::posix_spawn_file_actions_init(&actions) != 0) return false;
    struct ActionsGuard {
        posix_spawn_file_actions_t* ptr;
        ~ActionsGuard() { ::posix_spawn_file_actions_destroy(ptr); }
    } actions_guard{&actions};

    if (::posix_spawn_file_actions_adddup2(&actions, write_fd.fd, STDOUT_FILENO) != 0 ||
        ::posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0) != 0 ||
        ::posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0) != 0) {
        return false;
    }

    posix_spawnattr_t attr;
    if (::posix_spawnattr_init(&attr) != 0) return false;
    struct AttrGuard {
        posix_spawnattr_t* ptr;
        ~AttrGuard() { ::posix_spawnattr_destroy(ptr); }
    } attr_guard{&attr};

    const short flags = POSIX_SPAWN_SETPGROUP | caliper::platform::child_descriptor_flags();
    if (::posix_spawnattr_setflags(&attr, flags) != 0 ||
        ::posix_spawnattr_setpgroup(&attr, 0) != 0) {
        return false;
    }

    char* empty_env[] = {nullptr};
    char** raw_env = caliper::platform::environment();
    char** envp = raw_env ? raw_env : empty_env;

    pid_t pid = 0;
    const int spawn_rc = ::posix_spawn(&pid, python_exe.c_str(), &actions, &attr, argv.data(), envp);
    write_fd.reset();
    if (spawn_rc != 0) return false;

    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + std::chrono::milliseconds(kProbeTimeoutMs);

    bool eof = false;
    bool failed = false;
    while (!eof) {
        const auto now = Clock::now();
        if (now >= deadline) {
            failed = true;
            break;
        }
        const auto remaining_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        int wait_ms = 1;
        if (remaining_ms >= static_cast<long long>(std::numeric_limits<int>::max())) {
            wait_ms = std::numeric_limits<int>::max();
        } else if (remaining_ms > 0) {
            wait_ms = static_cast<int>(remaining_ms);
        }

        struct pollfd pfd{};
        pfd.fd = read_fd.fd;
        pfd.events = POLLIN;
        const int prc = ::poll(&pfd, 1, wait_ms);
        if (prc < 0) {
            if (errno == EINTR) continue;
            failed = true;
            break;
        }
        if (prc == 0) continue;

        if (pfd.revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) {
            for (;;) {
                char buf[4096];
                const ssize_t n = ::read(read_fd.fd, buf, sizeof(buf));
                if (n > 0) {
                    const size_t chunk = static_cast<size_t>(n);
                    if (output->size() + chunk > kMaxProbeOutputBytes) {
                        failed = true;
                        break;
                    }
                    output->append(buf, chunk);
                    continue;
                }
                if (n == 0) {
                    eof = true;
                    break;
                }
                if (errno == EINTR) continue;
                if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                failed = true;
                break;
            }
            if (failed) break;
        }
    }

    read_fd.reset();
    if (failed) {
        caliper::stop_group(pid);
        output->clear();
        return false;
    }

    int status = 0;
    bool reaped = false;
    for (;;) {
        const pid_t w = ::waitpid(pid, &status, WNOHANG);
        if (w == pid) {
            reaped = true;
            break;
        }
        if (w < 0) {
            if (errno == EINTR) continue;
            output->clear();
            return false;
        }
        if (Clock::now() >= deadline) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (!reaped) {
        caliper::stop_group(pid);
        output->clear();
        return false;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

int PosixTools::run_uv(const std::vector<std::string>& args,
                     const std::string& runtime_dir,
                     const char* action_label,
                     std::ostream& out,
                     std::ostream& err) const {
    if (args.empty()) return 1;

    std::vector<std::string> copy = args;
    std::vector<char*> argv;
    argv.reserve(copy.size() + 1);
    for (std::string& a : copy) argv.push_back(a.data());
    argv.push_back(nullptr);

    std::vector<std::string> env_storage;
    bool has_uv_python_dir = false;
    if (char** raw_env = caliper::platform::environment()) {
        for (char** e = raw_env; *e; ++e) {
            std::string entry(*e);
            if (entry.rfind("UV_PYTHON_INSTALL_DIR=", 0) == 0) {
                if (entry.size() > std::strlen("UV_PYTHON_INSTALL_DIR=")) {
                    has_uv_python_dir = true;
                    env_storage.push_back(std::move(entry));
                }
                continue;
            }
            env_storage.push_back(std::move(entry));
        }
    }
    if (!has_uv_python_dir && !runtime_dir.empty()) {
        env_storage.push_back("UV_PYTHON_INSTALL_DIR=" + (fs::path(runtime_dir) / "python").string());
    }
    std::vector<char*> envp;
    envp.reserve(env_storage.size() + 1);
    for (std::string& e : env_storage) envp.push_back(e.data());
    envp.push_back(nullptr);

    int out_fds[2] = {-1, -1};
    int err_fds[2] = {-1, -1};
    if (::pipe(out_fds) != 0) {
        err << "caliper: pipe failed: " << std::strerror(errno) << "\n";
        return 1;
    }
    ScopedFd out_read(out_fds[0]);
    ScopedFd out_write(out_fds[1]);
    if (::pipe(err_fds) != 0) {
        err << "caliper: pipe failed: " << std::strerror(errno) << "\n";
        return 1;
    }
    ScopedFd err_read(err_fds[0]);
    ScopedFd err_write(err_fds[1]);

    if (!set_cloexec(out_read.fd) || !set_cloexec(out_write.fd) ||
        !set_cloexec(err_read.fd) || !set_cloexec(err_write.fd) ||
        !move_above_stdio(out_write) || !move_above_stdio(err_write) ||
        !set_nonblock(out_read.fd) || !set_nonblock(err_read.fd)) {
        err << "caliper: failed to configure pipes for uv\n";
        return 1;
    }

    posix_spawn_file_actions_t actions;
    if (::posix_spawn_file_actions_init(&actions) != 0) {
        err << "caliper: failed to initialize process actions for uv\n";
        return 1;
    }
    struct ActionsGuard {
        posix_spawn_file_actions_t* ptr;
        ~ActionsGuard() { ::posix_spawn_file_actions_destroy(ptr); }
    } actions_guard{&actions};

    if (::posix_spawn_file_actions_adddup2(&actions, out_write.fd, STDOUT_FILENO) != 0 ||
        ::posix_spawn_file_actions_adddup2(&actions, err_write.fd, STDERR_FILENO) != 0 ||
        ::posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0) != 0) {
        err << "caliper: failed to attach stdio for uv\n";
        return 1;
    }

    pid_t pid = 0;
    const int spawn_rc = ::posix_spawn(&pid, argv[0], &actions, nullptr, argv.data(), envp.data());
    out_write.reset();
    err_write.reset();
    if (spawn_rc != 0) {
        err << "caliper: could not run " << args[0] << ": " << std::strerror(spawn_rc) << "\n";
        return 1;
    }

    auto drain_fd = [](ScopedFd& sfd, std::ostream& dst) {
        char buf[4096];
        for (;;) {
            const ssize_t n = ::read(sfd.fd, buf, sizeof(buf));
            if (n > 0) {
                dst.write(buf, n);
                dst.flush();
                continue;
            }
            if (n == 0) {
                sfd.reset();
                return;
            }
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) return;
            sfd.reset();
            return;
        }
    };

    while (out_read.fd >= 0 || err_read.fd >= 0) {
        struct pollfd pfds[2]{};
        int idx_out = -1;
        int idx_err = -1;
        nfds_t count = 0;
        if (out_read.fd >= 0) {
            idx_out = static_cast<int>(count);
            pfds[count].fd = out_read.fd;
            pfds[count].events = POLLIN;
            ++count;
        }
        if (err_read.fd >= 0) {
            idx_err = static_cast<int>(count);
            pfds[count].fd = err_read.fd;
            pfds[count].events = POLLIN;
            ++count;
        }
        const int prc = ::poll(pfds, count, -1);
        if (prc < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (idx_out >= 0 && (pfds[idx_out].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL))) {
            drain_fd(out_read, out);
        }
        if (idx_err >= 0 && (pfds[idx_err].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL))) {
            drain_fd(err_read, err);
        }
    }

    out_read.reset();
    err_read.reset();

    int status = 0;
    const bool collected = wait_for_tool(pid, status);
    if (collected && WIFEXITED(status)) {
        if (WEXITSTATUS(status) == 0) return 0;
        err << "caliper: " << action_label << " failed with exit status " << WEXITSTATUS(status) << "\n";
    } else if (collected && WIFSIGNALED(status)) {
        err << "caliper: " << action_label << " terminated by signal " << WTERMSIG(status) << "\n";
    } else {
        err << "caliper: " << action_label << " failed\n";
    }
    return 1;
}

bool PosixTools::capture(const std::vector<std::string>& args,
                        const std::set<std::string>& unset_env,
                        std::string* output) const {
    output->clear();
    if (args.empty()) return false;

    std::vector<std::string> copy = args;
    std::vector<char*> argv;
    argv.reserve(copy.size() + 1);
    for (std::string& a : copy) argv.push_back(a.data());
    argv.push_back(nullptr);

    std::vector<std::string> env_storage = build_child_env({}, unset_env);
    std::vector<char*> envp;
    envp.reserve(env_storage.size() + 1);
    for (std::string& e : env_storage) envp.push_back(e.data());
    envp.push_back(nullptr);

    int pipe_fds[2] = {-1, -1};
    if (::pipe(pipe_fds) != 0) return false;
    ScopedFd read_fd(pipe_fds[0]);
    ScopedFd write_fd(pipe_fds[1]);
    if (!set_cloexec(read_fd.fd) || !set_cloexec(write_fd.fd) ||
        !move_above_stdio(write_fd) || !set_nonblock(read_fd.fd)) {
        return false;
    }

    posix_spawn_file_actions_t actions;
    if (::posix_spawn_file_actions_init(&actions) != 0) return false;
    struct ActionsGuard {
        posix_spawn_file_actions_t* ptr;
        ~ActionsGuard() { ::posix_spawn_file_actions_destroy(ptr); }
    } actions_guard{&actions};

    if (::posix_spawn_file_actions_adddup2(&actions, write_fd.fd, STDOUT_FILENO) != 0 ||
        ::posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0) != 0 ||
        ::posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0) != 0) {
        return false;
    }

    posix_spawnattr_t attr;
    if (::posix_spawnattr_init(&attr) != 0) return false;
    struct AttrGuard {
        posix_spawnattr_t* ptr;
        ~AttrGuard() { ::posix_spawnattr_destroy(ptr); }
    } attr_guard{&attr};

    const short flags = POSIX_SPAWN_SETPGROUP | caliper::platform::child_descriptor_flags();
    if (::posix_spawnattr_setflags(&attr, flags) != 0 ||
        ::posix_spawnattr_setpgroup(&attr, 0) != 0) {
        return false;
    }

    pid_t pid = 0;
    const int spawn_rc = ::posix_spawn(&pid, argv[0], &actions, &attr, argv.data(), envp.data());
    write_fd.reset();
    if (spawn_rc != 0) return false;

    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + std::chrono::milliseconds(kGitProbeTimeoutMs);

    bool eof = false;
    bool failed = false;
    while (!eof) {
        const auto now = Clock::now();
        if (now >= deadline) {
            failed = true;
            break;
        }
        const auto remaining_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        int wait_ms = 1;
        if (remaining_ms >= static_cast<long long>(std::numeric_limits<int>::max())) {
            wait_ms = std::numeric_limits<int>::max();
        } else if (remaining_ms > 0) {
            wait_ms = static_cast<int>(remaining_ms);
        }

        struct pollfd pfd{};
        pfd.fd = read_fd.fd;
        pfd.events = POLLIN;
        const int prc = ::poll(&pfd, 1, wait_ms);
        if (prc < 0) {
            if (errno == EINTR) continue;
            failed = true;
            break;
        }
        if (prc == 0) continue;

        if (pfd.revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) {
            for (;;) {
                char buf[4096];
                const ssize_t n = ::read(read_fd.fd, buf, sizeof(buf));
                if (n > 0) {
                    const size_t chunk = static_cast<size_t>(n);
                    if (output->size() + chunk > kMaxProbeOutputBytes) {
                        failed = true;
                        break;
                    }
                    output->append(buf, chunk);
                    continue;
                }
                if (n == 0) {
                    eof = true;
                    break;
                }
                if (errno == EINTR) continue;
                if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                failed = true;
                break;
            }
            if (failed) break;
        }
    }

    read_fd.reset();
    if (failed) {
        caliper::stop_group(pid);
        output->clear();
        return false;
    }

    int status = 0;
    bool reaped = false;
    for (;;) {
        const pid_t w = ::waitpid(pid, &status, WNOHANG);
        if (w == pid) {
            reaped = true;
            break;
        }
        if (w < 0) {
            if (errno == EINTR) continue;
            output->clear();
            return false;
        }
        if (Clock::now() >= deadline) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (!reaped) {
        caliper::stop_group(pid);
        output->clear();
        return false;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

// Runs a child command with optional working directory and environment overrides,
// streaming output to `out`/`err` (or capturing into `captured_output` when quiet),
// with optional async cancellation and progress-line forwarding from `opts`.
int PosixTools::run_demo_tool(const std::vector<std::string>& args,
                   const std::string& cwd,
                   const std::vector<std::pair<std::string, std::string>>& env_overrides,
                   const std::set<std::string>& env_unset,
                   const DemoInstallOptions& opts,
                   std::ostream& out,
                   std::ostream& err,
                   std::string* captured_output) const {
    if (args.empty()) return 1;
    if (demo_cancelled(opts)) {
        err << "caliper: cancelled\n";
        return 1;
    }

    const bool quiet = opts.json_output;
    std::vector<std::string> copy = args;
    std::vector<char*> argv;
    argv.reserve(copy.size() + 1);
    for (std::string& a : copy) argv.push_back(a.data());
    argv.push_back(nullptr);

    std::vector<std::string> env_storage = build_child_env(env_overrides, env_unset);
    std::vector<char*> envp;
    envp.reserve(env_storage.size() + 1);
    for (std::string& e : env_storage) envp.push_back(e.data());
    envp.push_back(nullptr);

    int out_fds[2] = {-1, -1};
    int err_fds[2] = {-1, -1};
    if (::pipe(out_fds) != 0) {
        err << "caliper: pipe failed: " << std::strerror(errno) << "\n";
        return 1;
    }
    ScopedFd out_read(out_fds[0]);
    ScopedFd out_write(out_fds[1]);
    if (::pipe(err_fds) != 0) {
        err << "caliper: pipe failed: " << std::strerror(errno) << "\n";
        return 1;
    }
    ScopedFd err_read(err_fds[0]);
    ScopedFd err_write(err_fds[1]);

    if (!set_cloexec(out_read.fd) || !set_cloexec(out_write.fd) ||
        !set_cloexec(err_read.fd) || !set_cloexec(err_write.fd) ||
        !move_above_stdio(out_write) || !move_above_stdio(err_write) ||
        !set_nonblock(out_read.fd) || !set_nonblock(err_read.fd)) {
        err << "caliper: failed to configure pipes for " << args[0] << "\n";
        return 1;
    }

    posix_spawn_file_actions_t actions;
    if (::posix_spawn_file_actions_init(&actions) != 0) {
        err << "caliper: failed to initialize process actions for " << args[0] << "\n";
        return 1;
    }
    struct ActionsGuard {
        posix_spawn_file_actions_t* ptr;
        ~ActionsGuard() { ::posix_spawn_file_actions_destroy(ptr); }
    } actions_guard{&actions};

    if (::posix_spawn_file_actions_adddup2(&actions, out_write.fd, STDOUT_FILENO) != 0 ||
        ::posix_spawn_file_actions_adddup2(&actions, err_write.fd, STDERR_FILENO) != 0 ||
        ::posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0) != 0) {
        err << "caliper: failed to attach stdio for " << args[0] << "\n";
        return 1;
    }
    if (!cwd.empty() && !caliper::platform::add_chdir(&actions, cwd)) {
        err << "caliper: failed to set working directory " << cwd << "\n";
        return 1;
    }

    posix_spawnattr_t attr;
    if (::posix_spawnattr_init(&attr) != 0) {
        err << "caliper: failed to initialize process attributes for " << args[0] << "\n";
        return 1;
    }
    struct AttrGuard {
        posix_spawnattr_t* ptr;
        ~AttrGuard() { ::posix_spawnattr_destroy(ptr); }
    } attr_guard{&attr};
    const short flags = POSIX_SPAWN_SETPGROUP | caliper::platform::child_descriptor_flags();
    if (::posix_spawnattr_setflags(&attr, flags) != 0 ||
        ::posix_spawnattr_setpgroup(&attr, 0) != 0) {
        err << "caliper: failed to configure process group for " << args[0] << "\n";
        return 1;
    }

    pid_t pid = 0;
    const int spawn_rc = ::posix_spawn(&pid, argv[0], &actions, &attr, argv.data(), envp.data());
    out_write.reset();
    err_write.reset();
    if (spawn_rc != 0) {
        err << "caliper: could not run " << args[0] << ": " << std::strerror(spawn_rc) << "\n";
        return 1;
    }
    if (opts.on_child_pid) opts.on_child_pid(static_cast<std::int64_t>(pid));

    std::string out_line, err_line;
    auto feed_progress = [&](std::string& line_buf, const char* data, size_t len) {
        if (!opts.on_progress) return;
        for (size_t i = 0; i < len; ++i) {
            const char c = data[i];
            if (c == '\n' || c == '\r') {
                const std::string line = trim_output(line_buf);
                if (!line.empty()) opts.on_progress(line);
                line_buf.clear();
            } else if (line_buf.size() < 512) {
                line_buf.push_back(c);
            }
        }
    };

    auto drain_fd = [&](ScopedFd& sfd, std::ostream& dst, std::string& line_buf) {
        char buf[4096];
        for (;;) {
            const ssize_t n = ::read(sfd.fd, buf, sizeof(buf));
            if (n > 0) {
                if (captured_output) captured_output->append(buf, static_cast<size_t>(n));
                feed_progress(line_buf, buf, static_cast<size_t>(n));
                if (!quiet) {
                    dst.write(buf, n);
                    dst.flush();
                }
                continue;
            }
            if (n == 0) {
                if (opts.on_progress && !line_buf.empty()) {
                    const std::string line = trim_output(line_buf);
                    if (!line.empty()) opts.on_progress(line);
                    line_buf.clear();
                }
                sfd.reset();
                return;
            }
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) return;
            sfd.reset();
            return;
        }
    };

    bool cancelled = demo_cancelled(opts);
    while (!cancelled && (out_read.fd >= 0 || err_read.fd >= 0)) {
        struct pollfd pfds[2]{};
        int idx_out = -1;
        int idx_err = -1;
        nfds_t count = 0;
        if (out_read.fd >= 0) {
            idx_out = static_cast<int>(count);
            pfds[count].fd = out_read.fd;
            pfds[count].events = POLLIN;
            ++count;
        }
        if (err_read.fd >= 0) {
            idx_err = static_cast<int>(count);
            pfds[count].fd = err_read.fd;
            pfds[count].events = POLLIN;
            ++count;
        }
        const int prc = ::poll(pfds, count, opts.cancel ? 50 : -1);
        if (prc < 0) {
            if (errno == EINTR) {
                cancelled = demo_cancelled(opts);
                continue;
            }
            break;
        }
        if (idx_out >= 0 && (pfds[idx_out].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL))) {
            drain_fd(out_read, out, out_line);
        }
        if (idx_err >= 0 && (pfds[idx_err].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL))) {
            drain_fd(err_read, err, err_line);
        }
        cancelled = demo_cancelled(opts);
    }

    out_read.reset();
    err_read.reset();

    if (opts.on_child_pid) opts.on_child_pid(0);
    if (cancelled || demo_cancelled(opts)) {
        caliper::stop_group(pid);
        err << "caliper: cancelled\n";
        return 1;
    }

    int status = 0;
    if (opts.cancel) {
        for (;;) {
            const pid_t w = ::waitpid(pid, &status, WNOHANG);
            if (w == pid) break;
            if (w < 0) {
                if (errno == EINTR) continue;
                return 1;
            }
            if (demo_cancelled(opts)) {
                caliper::stop_group(pid);
                err << "caliper: cancelled\n";
                return 1;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    } else if (!wait_for_tool(pid, status)) {
        return 1;
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return 1;
}

}  // namespace

bool is_program(const fs::path& p) {
    std::error_code ec;
    if (!fs::is_regular_file(p, ec)) return false;
    return ::access(p.c_str(), X_OK) == 0;
}

std::string fallback_git() {
    for (const char* fallback : {"/usr/bin/git", "/opt/homebrew/bin/git", "/usr/local/bin/git"}) {
        if (is_program(fs::path(fallback))) return fallback;
    }
    return {};
}

const ToolRunner* tool_runner() {
    static const PosixTools tools;
    return &tools;
}
}  // namespace caliper_host

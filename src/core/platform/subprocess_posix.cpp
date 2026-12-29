#include "core/platform/subprocess.h"

#include "core/platform/fd_io.h"
#include "core/platform/process_control.h"
#include "core/platform/spawn_options.h"
#include "core/platform/spawn_posix.h"
#include "protocol/caliper_codes.gen.h"
#include "protocol/platform/paths.h"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <poll.h>
#include <set>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace caliper_builder::acp {

namespace {

bool is_executable_file(const std::string& p) {
    struct stat st {};
    return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode) && access(p.c_str(), X_OK) == 0;
}

// The child's environment as NAME=VALUE strings.
std::vector<std::string> build_environment(const SpawnOptions& options) {
    std::vector<std::string> out;
    std::set<std::string> replaced;
    for (const auto& n : options.env_remove) replaced.insert(n);
    for (const auto& v : options.env) replaced.insert(v.name);
    if (options.inherit_environment) {
        for (char** e = caliper::platform::environment(); e && *e; ++e) {
            const std::string entry(*e);
            const auto eq = entry.find('=');
            const std::string name = eq == std::string::npos ? entry : entry.substr(0, eq);
            if (replaced.count(name) == 0) out.push_back(entry);
        }
    }
    for (const auto& v : options.env) out.push_back(v.name + "=" + v.value);
    return out;
}

std::string path_of(const std::vector<std::string>& env) {
    for (const auto& e : env)
        if (e.rfind("PATH=", 0) == 0) return e.substr(5);
    const char* p = std::getenv("PATH");
    return p ? std::string(p) : std::string("/usr/bin:/bin");
}

ExitStatus decode_status(int raw) {
    ExitStatus s;
    if (WIFEXITED(raw)) {
        s.exited = true;
        s.code = WEXITSTATUS(raw);
    } else if (WIFSIGNALED(raw)) {
        s.signal = WTERMSIG(raw);
    }
    return s;
}

void close_fd(int& fd) {
    if (fd >= 0) {
        close(fd);
        fd = -1;
    }
}

}  // namespace

std::string find_executable(const std::string& name, const std::string& path_list) {
    if (name.empty() || detail::has_nul(name)) return {};
    if (name.find('/') != std::string::npos) return is_executable_file(name) ? name : std::string();
    std::size_t start = 0;
    while (start <= path_list.size()) {
        const auto colon = path_list.find(':', start);
        std::string dir = path_list.substr(start, colon == std::string::npos ? std::string::npos : colon - start);
        if (dir.empty()) dir = ".";
        const std::string candidate = dir + "/" + name;
        if (is_executable_file(candidate)) return candidate;
        if (colon == std::string::npos) break;
        start = colon + 1;
    }
    return {};
}

struct Process::Impl {
    pid_t pid = -1;
    bool group = false;
    int in = -1;   // the child's stdin, our write end
    int out = -1;  // the child's stdout, our read end
    int err = -1;  // the child's stderr, our read end
    int interrupt = -1;  // A negative descriptor makes poll ignore this input.
    std::mutex wait_mutex;
    bool reaped = false;
    ExitStatus status;

    bool poll_exit() {
        std::lock_guard<std::mutex> lock(wait_mutex);
        if (reaped) return true;
        int raw = 0;
        const pid_t r = waitpid(pid, &raw, WNOHANG);
        if (r == pid) {
            reaped = true;
            status = decode_status(raw);
            return true;
        }
        if (r < 0 && errno == ECHILD) {  // reaped elsewhere; nothing more to learn
            reaped = true;
            return true;
        }
        return false;
    }
};

struct ProcessAccess {
    static Process::Impl& impl(Process& p) { return *p.impl_; }
};

Process::Process() : impl_(std::make_unique<Impl>()) {}

Process::~Process() {
    if (impl_ && impl_->pid > 0) terminate(2000);
    if (impl_) {
        close_fd(impl_->in);
        close_fd(impl_->out);
        close_fd(impl_->err);
    }
}

std::unique_ptr<Process> Process::spawn(const SpawnOptions& options, Error* error) {
    Error dummy;
    Error& e = error ? *error : dummy;
    e = detail::check_options(options);
    if (e) return nullptr;

    const std::vector<std::string> env = build_environment(options);
    const std::string program = find_executable(options.argv[0], path_of(env));
    if (program.empty()) {
        e = {caliper_codes::kProcessNotFound, "No program named " + detail::quote_arg(options.argv[0]) + " was found.", options.argv[0]};
        return nullptr;
    }

    int in_pipe[2] = {-1, -1};
    int out_pipe[2] = {-1, -1};
    int err_pipe[2] = {-1, -1};
    auto close_all = [&] {
        for (int* p : {in_pipe, out_pipe, err_pipe}) {
            close_fd(p[0]);
            close_fd(p[1]);
        }
    };
    if (!detail::make_pipe(in_pipe) || !detail::make_pipe(out_pipe) || !detail::make_pipe(err_pipe)) {
        close_all();
        e = {caliper_codes::kProcessSpawnFailed, std::string("Could not create pipes: ") + std::strerror(errno) + "."};
        return nullptr;
    }

    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attr;
    posix_spawn_file_actions_init(&actions);
    posix_spawnattr_init(&attr);
    posix_spawn_file_actions_adddup2(&actions, in_pipe[0], STDIN_FILENO);
    posix_spawn_file_actions_adddup2(&actions, out_pipe[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, err_pipe[1], STDERR_FILENO);
    const bool chdir_ok = options.cwd.empty() || caliper::platform::add_chdir(&actions, options.cwd);

    short flags = POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF;
    if (options.new_process_group) {
        flags |= POSIX_SPAWN_SETPGROUP;
        posix_spawnattr_setpgroup(&attr, 0);
    }
    flags |= caliper::platform::child_descriptor_flags();
    posix_spawnattr_setflags(&attr, flags);
    sigset_t empty_set;
    sigemptyset(&empty_set);
    posix_spawnattr_setsigmask(&attr, &empty_set);
    sigset_t defaults;
    sigemptyset(&defaults);
    for (int sig : {SIGPIPE, SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGCHLD}) sigaddset(&defaults, sig);
    posix_spawnattr_setsigdefault(&attr, &defaults);

    std::vector<char*> argv_c;
    for (const auto& a : options.argv) argv_c.push_back(const_cast<char*>(a.c_str()));
    argv_c.push_back(nullptr);
    std::vector<char*> env_c;
    for (const auto& v : env) env_c.push_back(const_cast<char*>(v.c_str()));
    env_c.push_back(nullptr);

    pid_t pid = -1;
    int rc = chdir_ok ? posix_spawn(&pid, program.c_str(), &actions, &attr, argv_c.data(), env_c.data()) : ENOTSUP;
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attr);
    close_fd(in_pipe[0]);
    close_fd(out_pipe[1]);
    close_fd(err_pipe[1]);
    if (rc != 0) {
        close_all();
        if (!chdir_ok)
            e = {caliper_codes::kProcessUnsupported, "This platform cannot start a child in another working folder.", options.cwd};
        else if (rc == ENOENT || rc == EACCES || rc == ENOEXEC)
            e = {caliper_codes::kProcessNotFound, "The program " + detail::quote_arg(program) + " could not be run: " + std::strerror(rc) + ".", program};
        else
            e = {caliper_codes::kProcessSpawnFailed, "Could not start " + detail::quote_arg(program) + ": " + std::strerror(rc) + ".", program};
        return nullptr;
    }

    std::unique_ptr<Process> p(new Process());
    p->impl_->pid = pid;
    p->impl_->group = options.new_process_group;
    p->impl_->in = in_pipe[1];
    p->impl_->out = out_pipe[0];
    p->impl_->err = err_pipe[0];
    detail::set_nonblocking(p->impl_->in);
    detail::set_nonblocking(p->impl_->out);
    detail::set_nonblocking(p->impl_->err);
    detail::set_nosigpipe(p->impl_->in);
    e = {};
    return p;
}

std::int64_t Process::pid() const { return impl_->pid; }

IoStatus Process::read_stdout(char* buffer, std::size_t capacity, std::size_t* got, int timeout_ms) {
    return detail::read_fd(impl_->out, buffer, capacity, got, timeout_ms);
}

IoStatus Process::read_stderr(char* buffer, std::size_t capacity, std::size_t* got, int timeout_ms) {
    return detail::read_fd(impl_->err, buffer, capacity, got, timeout_ms);
}

IoStatus Process::write_stdin(const char* data, std::size_t size, std::size_t* written, int timeout_ms) {
    return detail::write_fd(impl_->in, data, size, written, timeout_ms);
}

IoStatus Process::write_stdin_all(const char* data, std::size_t size, int timeout_ms) {
    return detail::write_fd_all(impl_->in, data, size, timeout_ms);
}

void Process::close_stdin() { close_fd(impl_->in); }

bool Process::try_wait(ExitStatus* status) {
    if (!impl_->poll_exit()) return false;
    if (status) *status = impl_->status;
    return true;
}

bool Process::wait_for(int timeout_ms, ExitStatus* status) {
    using clock = std::chrono::steady_clock;
    const auto deadline = clock::now() + std::chrono::milliseconds(timeout_ms < 0 ? 0 : timeout_ms);
    // Longer intervals reduce wakeups but delay detection of a child process exit.
    constexpr int kSteadyExitPollMs = 20;
    int nap_ms = 1;
    for (;;) {
        if (try_wait(status)) return true;
        if (timeout_ms >= 0 && clock::now() >= deadline) return false;
        pollfd wake{impl_->interrupt, POLLIN, 0};
        if (poll(&wake, 1, nap_ms) > 0) return false;
        nap_ms = nap_ms < kSteadyExitPollMs ? nap_ms * 2 : kSteadyExitPollMs;
    }
}

ExitStatus Process::terminate(int grace_ms) {
    close_stdin();
    ExitStatus status;
    if (try_wait(&status)) return status;
    const pid_t target = impl_->group ? -impl_->pid : impl_->pid;
    kill(target, SIGTERM);
    if (!wait_for(grace_ms < 0 ? 0 : grace_ms, &status)) {
        kill(target, SIGKILL);
        wait_for(-1, &status);
    }
    // Members of the group that ignored SIGTERM do not outlive their leader.
    if (impl_->group) kill(-impl_->pid, SIGKILL);
    return status;
}

RunResult run_process(const SpawnOptions& options, const RunLimits& limits) {
    RunResult result;
    std::unique_ptr<Process> p = Process::spawn(options, &result.error);
    if (!p) return result;
    Process::Impl& im = ProcessAccess::impl(*p);

    // A close of the write end wakes both poll calls, including a wait
    // after the child closed its output. Only this worker reaps the child.
    struct Interrupt {
        ProcessControl* control;
        Process::Impl& im;
        int writer = -1;

        ~Interrupt() {
            if (control) control->interrupt_with({});
            close_fd(writer);
            close_fd(im.interrupt);
        }
    } interrupt{limits.control, im};
    if (limits.control) {
        int ends[2];
        if (!detail::make_pipe(ends)) {
            result.error = {caliper_codes::kProcessSpawnFailed, "Could not create the process interrupt pipe."};
            return result;
        }
        im.interrupt = ends[0];
        interrupt.writer = ends[1];
        limits.control->interrupt_with([&interrupt] { close_fd(interrupt.writer); });
    }
    auto cancelled = [&] { return limits.control && limits.control->cancelled(); };

    using clock = std::chrono::steady_clock;
    const auto deadline = clock::now() + std::chrono::milliseconds(limits.timeout_ms < 0 ? 0 : limits.timeout_ms);
    std::size_t fed = 0;
    detail::PipeWriter input(im.in);
    if (limits.stdin_data.empty()) p->close_stdin();
    bool out_open = true;
    bool err_open = true;
    std::vector<char> buf(64 * 1024);

    auto take = [&](int& fd, std::string& sink, bool& truncated, bool& open) {
        std::size_t got = 0;
        const IoStatus st = detail::read_fd(fd, buf.data(), buf.size(), &got, 0);
        if (st == IoStatus::ok) {
            const std::size_t room = limits.max_output_bytes > sink.size() ? limits.max_output_bytes - sink.size() : 0;
            sink.append(buf.data(), got < room ? got : room);
            if (got > room) truncated = true;
        } else if (st == IoStatus::eof || st == IoStatus::error) {
            open = false;
        }
    };

    while ((out_open || err_open) && !cancelled()) {
        const auto now = clock::now();
        if (limits.timeout_ms >= 0 && now >= deadline) {
            result.timed_out = true;
            break;
        }
        const int wait_ms = limits.timeout_ms < 0
            ? -1
            : static_cast<int>(std::chrono::ceil<std::chrono::milliseconds>(deadline - now).count());
        // The interrupt descriptor and the child's three standard streams.
        pollfd fds[4] = {{im.interrupt, POLLIN, 0}};
        nfds_t n = 1;
        int out_i = -1, err_i = -1, in_i = -1;
        if (out_open) { fds[n] = {im.out, POLLIN, 0}; out_i = static_cast<int>(n++); }
        if (err_open) { fds[n] = {im.err, POLLIN, 0}; err_i = static_cast<int>(n++); }
        if (im.in >= 0) { fds[n] = input.entry(); in_i = static_cast<int>(n++); }
        const int r = poll(fds, n, wait_ms);
        if (fds[0].revents) break;
        if (r < 0 && errno != EINTR) break;
        if (r <= 0) continue;
        if (out_i >= 0 && fds[out_i].revents) take(im.out, result.out, result.out_truncated, out_open);
        if (err_i >= 0 && fds[err_i].revents) take(im.err, result.err, result.err_truncated, err_open);
        if (in_i >= 0 && fds[in_i].revents) {
            std::size_t w = 0;
            const IoStatus st = input.write(limits.stdin_data.data() + fed, limits.stdin_data.size() - fed, &w);
            fed += w;
            if (st == IoStatus::eof || st == IoStatus::error || fed >= limits.stdin_data.size()) p->close_stdin();
        }
    }

    if (!result.timed_out && !cancelled()) {
        const auto now = clock::now();
        const int left = limits.timeout_ms < 0
            ? -1
            : static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        if (p->wait_for(left < 0 && limits.timeout_ms >= 0 ? 0 : left, &result.status)) return result;
        result.timed_out = !cancelled();
    }
    // The interrupt must not shorten the child's existing SIGTERM grace.
    close_fd(im.interrupt);
    result.status = p->terminate(limits.kill_grace_ms);
    return result;
}

}  // namespace caliper_builder::acp

#pragma once
// A child process for the process-level tests (../commands/test_cli.cpp, ../../src/app/api/tests/test_api.cpp):
// started with posix_spawn, its standard output and error read through one
// pipe and optional standard input from a second pipe. A child that still
// runs when the test ends gets a request to end (end_child). POSIX only.
#ifndef _WIN32
#include "test_wait.h"

#include <doctest/doctest.h>

#include <cerrno>
#include <chrono>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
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

// Ends a child of this process. It asks with SIGTERM and waits for the exit, thus the child
// closes its windows and removes its shared memory. A child that does not follow fails the
// test and gets SIGKILL. The caller reaps it. `output` is the read end of the output of the
// child: the wait empties it, because a full pipe stops a child before its exit.
inline void end_child(pid_t pid, int output = -1) {
    siginfo_t info{};
    // Without this child, its id can belong to another process.
    if (::waitid(P_PID, pid, &info, WEXITED | WNOHANG | WNOWAIT) != 0) return;
    int done[2];
    if (::pipe(done) != 0) {
        FAIL_CHECK("no pipe for the end of process " << pid << ", and SIGKILL ended it");
        ::kill(pid, SIGKILL);
        return;
    }
    // poll() cannot wait for an exit, thus a thread waits and reports it on a pipe. A byte
    // reports it and not the end of the pipe, because a process that another thread starts
    // can inherit the write end. WNOWAIT leaves the exit status for the caller.
    std::thread watch([pid, write_end = done[1]] {
        siginfo_t exit{};
        while (::waitid(P_PID, pid, &exit, WEXITED | WNOWAIT) != 0 && errno == EINTR) {}
        while (::write(write_end, "", 1) < 0 && errno == EINTR) {}
    });
    ::kill(pid, SIGTERM);
    ::kill(pid, SIGCONT);   // a stopped process handles SIGTERM only after it continues
    const auto stuck = std::chrono::steady_clock::now() + kStuck;
    pollfd events[] = {{done[0], POLLIN, 0}, {output, POLLIN, 0}};
    while (!events[0].revents) {
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(stuck - std::chrono::steady_clock::now());
        if (left.count() <= 0) {
            FAIL_CHECK("process " << pid << " did not end after SIGTERM, and SIGKILL ended it");
            ::kill(pid, SIGKILL);
            break;
        }
        if (::poll(events, 2, static_cast<int>(left.count())) <= 0) continue;
        char discard[4096];
        // No more output: poll() ignores a negative descriptor.
        if (events[1].revents && ::read(output, discard, sizeof discard) == 0) events[1].fd = -1;
    }
    watch.join();
    ::close(done[0]);
    ::close(done[1]);
}

// The same for a process of src/core/platform/subprocess.h, which asks and waits itself.
template <class Process>
auto end_process(Process& process) {
    const auto status =
        process.terminate(static_cast<int>(std::chrono::milliseconds(kStuck).count()));
    CHECK_MESSAGE(status.signal != SIGKILL, "the process did not end after SIGTERM, and SIGKILL ended it");
    return status;
}

}  // namespace caliper_test

struct Proc {
    pid_t pid = -1;
    int out = -1;
    // Keep both ends on request to withhold EOF and check for unread input.
    int input_reader = -1;
    int input_writer = -1;
    std::string text;
    bool eof = false;   // the child and every process that inherited the pipe closed it
    int status = -1;

    bool start(const std::string& exe, const std::vector<std::string>& args, const std::vector<std::string>& env_add,
               const std::optional<std::string>& input = std::nullopt, bool keep_input_open = false) {
        int in[2];
        if (input) {
            if (::pipe(in) != 0) return false;
            // Fill the pipe before spawning. Large fixtures fail instead of blocking.
            const bool ready = input->empty() ||
                (::fcntl(in[1], F_SETFL, O_NONBLOCK) == 0 &&
                 ::write(in[1], input->data(), input->size()) == static_cast<ssize_t>(input->size()));
            if (ready && keep_input_open) input_writer = in[1];
            else ::close(in[1]);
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
            if (input_writer >= 0) posix_spawn_file_actions_addclose(&fa, input_writer);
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
        if (input && keep_input_open) input_reader = in[0];
        else if (input) ::close(in[0]);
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
        if (input_reader >= 0) ::close(input_reader);
        if (input_writer >= 0) ::close(input_writer);
    }
};

#endif

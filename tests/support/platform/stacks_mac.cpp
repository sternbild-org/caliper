#include "stacks.h"
#include <algorithm>
#include <cstdio>
#include <exception>
#include <string>
#include <vector>

#include <cerrno>
#include <memory>
#include <fcntl.h>
#include <libproc.h>
#include <pthread.h>
#include <signal.h>
#include <unistd.h>
#include <spawn.h>
#include <sys/wait.h>
namespace caliper_test {
namespace {

bool log_tool(const char* const argv[]) {
    // The sampler can suspend the observer. Use a file for the output.
    std::unique_ptr<FILE, decltype(&std::fclose)> output(std::tmpfile(), &std::fclose);
    if (!output) return false;
    const int fd = fileno(output.get());
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) return false;

    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) != 0) return false;
    posix_spawnattr_t attributes;
    if (posix_spawnattr_init(&attributes) != 0) {
        posix_spawn_file_actions_destroy(&actions);
        return false;
    }

    bool ready = posix_spawn_file_actions_adddup2(&actions, fd, STDOUT_FILENO) == 0 &&
                 posix_spawn_file_actions_adddup2(&actions, fd, STDERR_FILENO) == 0 &&
                 posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0) == 0;
    ready = ready && posix_spawnattr_setflags(&attributes, POSIX_SPAWN_CLOEXEC_DEFAULT) == 0;
    // The sampler needs no environment from the test.
    char* environment[] = {nullptr};
    pid_t child;
    const bool started = ready && posix_spawn(&child, argv[0], &actions, &attributes,
                                              const_cast<char* const*>(argv), environment) == 0;
    posix_spawnattr_destroy(&attributes);
    posix_spawn_file_actions_destroy(&actions);
    if (!started) return false;

    int status;
    pid_t result;
    do {
        result = waitpid(child, &status, 0);
    } while (result < 0 && errno == EINTR);

    std::rewind(output.get());
    char buffer[4096];
    while (const auto count = std::fread(buffer, 1, sizeof(buffer), output.get()))
        std::fwrite(buffer, 1, count, stderr);
    return result == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

std::vector<pid_t> child_processes() {
    // Without a buffer the call gives the room that the list can need.
    std::vector<pid_t> children(size_t(std::max(proc_listchildpids(getpid(), nullptr, 0), 0)));
    const int count = proc_listchildpids(getpid(), children.data(), int(children.size() * sizeof(pid_t)));
    children.resize(std::min(children.size(), size_t(std::max(count, 0))));
    return children;
}

bool sample_process(pid_t process) {
    const auto pid = std::to_string(process);
    const char* argv[] = {"/usr/bin/sample", pid.c_str(), "1", "-mayDie", "-file", "/dev/stdout", nullptr};
    return log_tool(argv);
}
}  // namespace

bool dump_thread_stacks() {
    // A case that waits for a child shows only the wait. The stacks of the child show the reason.
    // Read the list first, because each sampler is a child too.
    const auto children = child_processes();
    const bool sampled = sample_process(getpid());
    // A child can end before its turn. The report of this process is complete without it.
    for (const pid_t child : children) sample_process(child);
    return sampled;
}
}  // namespace caliper_test

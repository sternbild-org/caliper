#include "app/platform/open_url.h"
#include "app/platform/detached_posix.h"
#include "core/jobs/background_tasks.h"
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
namespace caliper_host {
bool spawn_detached(const std::vector<std::string>& args, std::string* why) {
    if (args.empty()) {
        if (why) *why = "nothing to start";
        return false;
    }
    std::vector<std::string> copy = args;
    std::vector<char*> argv;
    for (auto& a : copy) argv.push_back(a.data());
    argv.push_back(nullptr);
    // Only the standard descriptors reach the child, each on /dev/null, so
    // that no descriptor of the app (a listening socket, a pipe) passes to
    // it or to a browser it starts, and nothing it prints lands in the app's
    // output; the signal mask and dispositions are the defaults, and it
    // leads a process group of its own.
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attr;
    posix_spawn_file_actions_init(&actions);
    posix_spawnattr_init(&attr);
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    short flags = POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETPGROUP;
    posix_spawnattr_setflags(&attr, flags);
    posix_spawnattr_setpgroup(&attr, 0);
    sigset_t empty_set;
    sigemptyset(&empty_set);
    posix_spawnattr_setsigmask(&attr, &empty_set);
    sigset_t defaults;
    sigemptyset(&defaults);
    for (int sig : {SIGPIPE, SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGCHLD}) sigaddset(&defaults, sig);
    posix_spawnattr_setsigdefault(&attr, &defaults);
    pid_t pid = 0;
    const int rc = launch_detached(&pid, argv.data(), &actions, &attr);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attr);
    if (rc != 0) {
        if (why) *why = std::string("cannot start ") + args[0] + ": " + std::strerror(rc);
        return false;
    }
    // The opener can outlive the window that launched it. The process owns
    // its reaper and joins it on exit.
    static caliper::BackgroundTasks reapers;
    reapers.start([pid] {
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    });
    return true;
}
}

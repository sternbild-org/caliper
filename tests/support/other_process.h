#pragma once
// The other process of a test: the same program with a role for its main(), which starts
// with posix_spawn and thus has no part of the state of the test. Include doctest first.
// POSIX only.
#include "test_proc.h"

#include <sys/socket.h>
#ifdef __APPLE__
#include <crt_externs.h>
#endif

namespace caliper_test {

inline const char* test_program = nullptr;   // argv[0]

inline bool transfer(int fd, char* byte, bool send) {
    ssize_t n;
    do { n = send ? write(fd, byte, 1) : read(fd, byte, 1); } while (n < 0 && errno == EINTR);
    return n == 1;
}

// The same program with a role for main(). Its standard input and output carry one byte
// for each command and each reply.
struct OtherProcess {
    OtherProcess(const char* role, const std::string& root, const std::string& token) {
        REQUIRE(role != nullptr);   // without a role, the child runs this whole suite
        int channels[2];
        REQUIRE(socketpair(AF_UNIX, SOCK_STREAM, 0, channels) == 0);
        fd = channels[0];
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_addclose(&actions, channels[0]);
        posix_spawn_file_actions_adddup2(&actions, channels[1], STDIN_FILENO);
        posix_spawn_file_actions_adddup2(&actions, channels[1], STDOUT_FILENO);
        posix_spawn_file_actions_addclose(&actions, channels[1]);
        const char* args[] = {test_program, role, root.c_str(), token.c_str(), nullptr};
#ifdef __APPLE__
        char** environment = *_NSGetEnviron();
#else
        char** environment = environ;
#endif
        const int rc = posix_spawnp(&pid, test_program, &actions, nullptr,
                                    const_cast<char* const*>(args), environment);
        posix_spawn_file_actions_destroy(&actions);
        close(channels[1]);
        if (rc != 0) close(fd);
        REQUIRE(rc == 0);
    }
    OtherProcess(const OtherProcess&) = delete;
    OtherProcess& operator=(const OtherProcess&) = delete;
    ~OtherProcess() {
        if (pid > 0) {
            end_child(pid);
            finish();
        }
        close(fd);
    }

    void expect_reply() {
        char reply = 0;
        REQUIRE(transfer(fd, &reply, false));
        REQUIRE(reply == '!');
    }
    void send(char command) { REQUIRE(transfer(fd, &command, true)); }

    int finish() {
        int status = 0;
        pid_t reaped;
        do { reaped = waitpid(pid, &status, 0); } while (reaped < 0 && errno == EINTR);
        pid = -1;
        return reaped < 0 ? -1 : status;
    }

    int fd = -1;
    pid_t pid = -1;
};

}  // namespace caliper_test

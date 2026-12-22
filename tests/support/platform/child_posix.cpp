#include "child.h"
#include <iostream>
#include <string>
#include <csignal>
#include <spawn.h>
#include <unistd.h>

int child_process_mode(const std::string& mode, int argc, char** argv) {
    if (mode == "ignore-term") {
        std::signal(SIGTERM, SIG_IGN);
        std::cout << "ready" << std::endl;
        wait_for_termination();
    }
    if (mode == "close-stdin") {
        close(0);
        std::cout << "closed" << std::endl;
        wait_for_termination();
    }
    if (mode == "grandchild" && argc > 2) {
        pid_t pid = 0;
        char hang[] = "hang";
        char* child_argv[] = {argv[2], hang, nullptr};
        extern char** environ;
        if (posix_spawn(&pid, argv[2], nullptr, nullptr, child_argv, environ) != 0) return 70;
        std::cout << pid << std::endl;
        wait_for_termination();
    }
    if (mode == "raise-term") {
        std::raise(SIGTERM);
        return 0;
    }
    return 64;
}

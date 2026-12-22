// caliper_acp_test_child: a small program the subprocess tests start. Its
// first argument picks what it does:
//   exit <n>              exits with code n
//   echo                  copies its input to its output until end of file
//   spew <n>              writes n bytes to stdout and n bytes to stderr, interleaved
//   env <name>            prints the variable's value, or <unset>
//   pwd                   prints its working folder
//   hang                  sleeps until it is killed
//   ignore-term           ignores SIGTERM, prints "ready" and sleeps until killed
//   close-stdin           closes its input, prints "closed" and waits for termination
//   grandchild <self>     starts `<self> hang` as a child of its own, prints its
//                         pid and sleeps until killed
//   raise-term            ends itself with SIGTERM
#include <condition_variable>
#include <mutex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>

#include "../platform/child.h"


[[noreturn]] void wait_for_termination() {
    // The parent terminates the child after it verifies pipe closure or signal handling.
    std::mutex mutex;
    std::unique_lock lock(mutex);
    std::condition_variable event;
    for (;;) event.wait(lock);
}


int main(int argc, char** argv) {
    if (argc < 2) return 64;
    const std::string mode = argv[1];
    if (mode == "exit" && argc > 2) return std::atoi(argv[2]);
    if (mode == "echo") {
        char buf[4096];
        std::size_t n = 0;
        while ((n = std::fread(buf, 1, sizeof buf, stdin)) > 0) std::fwrite(buf, 1, n, stdout);
        return 0;
    }
    if (mode == "spew" && argc > 2) {
        const std::size_t total = std::strtoull(argv[2], nullptr, 10);
        std::string block(8192, 'o');
        std::string eblock(8192, 'e');
        for (std::size_t done = 0; done < total;) {
            const std::size_t n = std::min(block.size(), total - done);
            std::fwrite(block.data(), 1, n, stdout);
            std::fwrite(eblock.data(), 1, n, stderr);
            done += n;
        }
        return 0;
    }
    if (mode == "env" && argc > 2) {
        const char* v = std::getenv(argv[2]);
        std::cout << (v ? v : "<unset>");
        return 0;
    }
    if (mode == "pwd") {
        std::cout << std::filesystem::current_path().string();
        return 0;
    }
    if (mode == "hang") wait_for_termination();
    return child_process_mode(mode, argc, argv);
}

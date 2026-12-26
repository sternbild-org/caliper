#pragma once
// The state of a thread of this process, as the kernel reports it. A test uses it to act while
// another thread waits in a system call.
#include <cstdio>
#include <cstring>

#include <fcntl.h>
#include <sys/types.h>
#include <unistd.h>

namespace caliper_test {

// The letter in /proc/self/task/<tid>/stat: 'S' for a thread that sleeps. 0 when there is no such thread.
inline char thread_state(pid_t tid) {
    char path[64], text[512];
    std::snprintf(path, sizeof path, "/proc/self/task/%d/stat", (int)tid);
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    const ssize_t n = read(fd, text, sizeof text - 1);
    close(fd);
    if (n <= 0) return 0;
    text[n] = '\0';
    const char* end = std::strrchr(text, ')');
    return end && end[1] == ' ' ? end[2] : 0;
}

}  // namespace caliper_test

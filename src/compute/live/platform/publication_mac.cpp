#include "compute/live/platform/publication.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

namespace caliper_live {

// The call needs a name, and it goes before the object gets a size. A producer that is
// killed between the two calls thus leaves an empty name and no memory.
int new_segment_file() {
    for (;;) {
        uint64_t id;
        arc4random_buf(&id, sizeof id);
        char name[32];   // macOS allows 31 characters
        std::snprintf(name, sizeof name, "/caliper-%016llx", (unsigned long long)id);
        const int fd = shm_open(name, O_CREAT | O_EXCL | O_RDWR, 0600);
        if (fd < 0 && errno == EEXIST) continue;
        if (fd >= 0) shm_unlink(name);
        return fd;
    }
}

bool token_suffix(uint32_t& suffix) {
    suffix = arc4random_uniform(0x1000000u);
    return true;
}

const char* program_name() {
    const char* name = getprogname();
    return name ? name : "caliper";
}

// macOS has one PID namespace.
bool ProcessNamespace::read() { return true; }
bool ProcessNamespace::current() const { return true; }

}  // namespace caliper_live

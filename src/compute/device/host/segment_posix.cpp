#include "compute/device/host/host.h"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace caliper::device::host {

bool shared_segments() { return true; }

std::shared_ptr<void> map(const SegmentSpec& spec, bool create, std::string& error) {
    // POSIX shared memory names have one leading slash. Only the producer
    // can create the object, and only its user can read and write the pages.
    const auto name = "/" + spec.name;
    if (spec.name.find('/') != std::string::npos ||
        spec.bytes > static_cast<uint64_t>(std::numeric_limits<off_t>::max())) {
        error = "Invalid POSIX segment name or length.";
        return {};
    }
    const int fd = shm_open(name.c_str(), create ? O_CREAT | O_EXCL | O_RDWR : O_RDWR, 0600);
    if (fd < 0) {
        error = std::strerror(errno);
        return {};
    }
    const auto bytes = static_cast<off_t>(spec.bytes);
    int failure = 0;
    if (create) {
#ifdef __linux__
        // Reserve tmpfs pages before a write can fault with SIGBUS.
        failure = posix_fallocate(fd, 0, bytes);
#else
        if (ftruncate(fd, bytes) != 0) failure = errno;
#endif
    } else {
        // mmap can succeed beyond the object end and fault on first access.
        struct stat st{};
        if (fstat(fd, &st) != 0) failure = errno;
        else if (st.st_size < bytes) failure = EINVAL;
    }
    void* base = MAP_FAILED;
    if (!failure) {
        base = mmap(nullptr, spec.bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (base == MAP_FAILED) failure = errno;
    }
    close(fd);
    if (failure) {
        if (create) shm_unlink(name.c_str());
        error = std::strerror(failure);
        return {};
    }
    // The reader can finish after the producer removes the name.
    return {base, [name, create, bytes](void* p) {
        if (create) shm_unlink(name.c_str());
        munmap(p, bytes);
    }};
}

}  // namespace caliper::device::host

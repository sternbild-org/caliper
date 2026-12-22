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
        errno = EINVAL;
        return {};
    }
    const bool named = !spec.file;
    const int fd = named ? shm_open(name.c_str(), create ? O_CREAT | O_EXCL | O_RDWR : O_RDWR, 0600)
                         : spec.file->descriptor;
    if (fd < 0) {
        const int reason = errno;
        error = std::strerror(reason);
        errno = reason;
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
#ifdef __linux__
        // A live slot can fault even at the correct size on sparse tmpfs.
        // stat counts 512-byte blocks. Reserve the actual extent on this inode.
        else if (!named) {
            if (st.st_size != bytes || st.st_blocks < 0 || st.st_blocks < bytes / 512)
                failure = EINVAL;
            else
                failure = posix_fallocate(fd, 0, bytes);
        }
#endif
    }
    void* base = MAP_FAILED;
    if (!failure) {
        base = mmap(nullptr, spec.bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (base == MAP_FAILED) failure = errno;
    }
    if (named) close(fd);
    else spec.file->failure = failure;
    if (failure) {
        if (named && create) shm_unlink(name.c_str());
        error = std::strerror(failure);
        errno = failure;
        return {};
    }
    // The reader can finish after the producer removes the name.
    return {base, [name, unlink_name = named && create, bytes](void* p) {
        if (unlink_name) shm_unlink(name.c_str());
        munmap(p, bytes);
    }};
}

}  // namespace caliper::device::host

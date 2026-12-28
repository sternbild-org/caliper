// File descriptors of shared memory and events. The driver takes the descriptor
// of a successful import, thus each import gets a duplicate of its own.
#include "compute/device/cuda/cuda_interop.h"

#include <fcntl.h>
#include <unistd.h>

namespace caliper::device {
namespace {
namespace cu = caliper_host::cudadrv;

struct Duplicate {
    int fd;
    explicit Duplicate(void* handle)
        : fd(fcntl(int(reinterpret_cast<intptr_t>(handle)), F_DUPFD_CLOEXEC, STDERR_FILENO + 1)) {}
    ~Duplicate() {
        if (fd >= 0) close(fd);
    }
    bool taken() {
        fd = -1;
        return true;
    }
};
}  // namespace

bool import_memory(void* handle, cu::ExternalMemoryHandleDesc description, cu::CUexternalMemory* out) {
    Duplicate copy(handle);
    description.type = cu::kExtMemHandleTypeOpaqueFd;
    description.handle.fd = copy.fd;
    return copy.fd >= 0 && !cu::api()->cuImportExternalMemory(out, &description) && copy.taken();
}

bool import_timeline(void* handle, cu::CUexternalSemaphore* out) {
    Duplicate copy(handle);
    cu::ExternalSemaphoreHandleDesc description{};
    description.type = cu::kExtSemHandleTypeTimelineOpaqueFd;
    description.handle.fd = copy.fd;
    return copy.fd >= 0 && !cu::api()->cuImportExternalSemaphore(out, &description) && copy.taken();
}
}  // namespace caliper::device

#include "compute/live/platform/publication.h"

namespace caliper_live {

int allocate_shm(const std::string& name, uint64_t len, int& fd);
void discard_shm(const std::string& name);

std::shared_ptr<void> NewShm::create(const std::string& name, uint64_t len, int* error) {
    if (!mapping_length_ok(len)) { *error = EOVERFLOW; return {}; }
    *error = allocate_shm(name, len, fd);
    if (fd < 0) return {};
    if (!*error) {
        void* base = mmap(nullptr, (size_t)len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (base != MAP_FAILED) return own_mapping(base, (size_t)len);
        *error = errno;
    }
    discard_shm(name);
    return {};
}

}  // namespace caliper_live

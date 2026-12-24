#include "compute/live/platform/publication.h"

namespace caliper_live {

int create_shm(const std::string& name);
void discard_shm(const std::string& name);

std::shared_ptr<void> NewShm::create(const std::string& name, uint64_t len, int* error) {
    if (!mapping_length_ok(len)) { *error = EOVERFLOW; return {}; }
    fd = create_shm(name);
    if (fd < 0) { *error = errno; return {}; }
    caliper::device::SegmentFile file{fd};
    std::string reason;
    auto segment = adapter->create_segment({{}, len, 0, &file, device}, reason);
    if (segment) {
        *error = 0;
        if (native && segment->memory.kind == caliper::device::ExternalKind::NativeBuffer)
            *native = segment->data;
        return {segment->memory.owner, segment->host_pointer};
    }
    *error = file.failure ? file.failure : EINVAL;
    discard_shm(name);
    return {};
}

}  // namespace caliper_live

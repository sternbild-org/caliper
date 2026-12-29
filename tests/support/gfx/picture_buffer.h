// A tensor for an offscreen core. Keep its allocation alive until the last readback.
#pragma once

#include <caliper/services/tensor_bridge_v1_2.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace picture_test {

struct Buffer {
    void* data = nullptr;
    void* contents = nullptr;  // CPU address in shared storage
    std::shared_ptr<const void> owner;
    void* handle = nullptr;    // for import_allocation
    size_t size = 0;
    uint32_t handle_type = 0;
};

extern const CaliperDeviceKind device_kind;
bool available();
Buffer allocate(const std::vector<uint8_t>& bytes, bool private_storage, bool for_import);
void write_shared(const CaliperTensor& out, const void* bytes, size_t size);

// Offsets in the shared cases start after the same filler on each device.
inline Buffer buffer(const void* bytes, size_t size, size_t offset, bool private_storage = false,
                     bool for_import = false) {
    std::vector<uint8_t> blob(offset + size, 0xab);
    if (bytes) std::copy_n(static_cast<const uint8_t*>(bytes), size, blob.data() + offset);
    return allocate(blob, private_storage, for_import);
}

}  // namespace picture_test

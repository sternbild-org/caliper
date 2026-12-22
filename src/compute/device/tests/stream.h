// A stream adapter supplies real device storage and a queued copy for the
// common conformance cases. Only the test executable links these callbacks.
#pragma once
#include <caliper/tensor.h>
#include <map>
#include <memory>

namespace caliper::device::tests {
struct StreamFixture {
    std::shared_ptr<void> (*allocate)(size_t bytes);
    bool (*write)(void* data, const void* source, size_t bytes);
    bool (*submit)(void* destination, const void* data, size_t bytes, void* stream);
};
inline std::map<CaliperDeviceKind, StreamFixture> streams;
}  // namespace caliper::device::tests

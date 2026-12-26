// SharedBuffer exports a native allocation as a host or device tensor.
// The caller thread creates the buffer. Each capsule and snapshot keeps
// the segment alive until its own release. Invalid shapes or types throw.
// The producer supplies the values and controls slot reuse.
#pragma once

#include "compute/device/device_adapter.h"
#include "dlpack.h"
#include <caliper/tensor.h>

#include <nanobind/nanobind.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace caliper_py {

bool dtype_from_name(const std::string& s, DLDataType* dl, CaliperDType* cd, size_t* item);

class SharedBuffer {
public:
    explicit SharedBuffer(size_t nbytes);

    nanobind::object dlpack(const std::string& device, const std::string& dtype,
                            const std::vector<int64_t>& shape) const;
    size_t nbytes() const { return nbytes_; }
    uintptr_t address() const { return (uintptr_t)buf_->host_pointer; }
    uintptr_t handle() const { return (uintptr_t)buf_->data; }
    std::shared_ptr<caliper::device::Segment> buffer() const { return buf_; }

private:
    std::shared_ptr<caliper::device::Segment> buf_;
    size_t nbytes_ = 0;
};

}  // namespace caliper_py

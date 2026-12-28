// The tensor retains its backing store until the last view releases it.
// One writer opens a file range before publication. Readers borrow its
// immutable bytes. A failed open returns an error and no usable range.
#pragma once

#include "core/loaders/tensor.h"

namespace caliper_builder {

struct TensorData::Storage {
    std::vector<uint8_t> bytes;
    std::shared_ptr<const void> shared;   // the owner of the bytes of a TensorData::share()
    void* map_base = nullptr;
    std::size_t map_length = 0;
    ~Storage();
    Error read_range(const std::string& path, uint64_t offset, uint64_t nbytes, const uint8_t*& data);
};

}  // namespace caliper_builder

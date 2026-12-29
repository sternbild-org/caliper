// The bridge and the renderer use the same byte range for a tensor import.
#pragma once

#include <caliper/tensor.h>

#include <cstdint>

namespace caliper_host {

// An unknown element type has no size.
int tensor_dtype_size(CaliperDType dtype);

// The span includes any gaps between elements. A zero stride repeats one element.
bool tensor_extent_elems(const CaliperTensor& t, int64_t* out);

// A zero extent rejects an invalid shape, stride or element type.
uint64_t tensor_extent_bytes(const CaliperTensor& t);

}  // namespace caliper_host

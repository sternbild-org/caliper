// The memory that a tensor addresses, from its shape, strides and element type.
// The bridge and the renderers check it before they give an address to a driver.
#pragma once

#include <caliper/tensor.h>

#include <cstdint>

namespace caliper::device {

inline int dtype_size(CaliperDType d) {
    switch (d) {
        case CALIPER_DT_F32:
        case CALIPER_DT_I32:  return 4;
        case CALIPER_DT_F16:
        case CALIPER_DT_BF16: return 2;
        case CALIPER_DT_I64:  return 8;
        case CALIPER_DT_U8:   return 1;
    }
    return 0;
}

// Finding #1 (C2 review): compute the tensor's extent — max linear element
// index + 1 from shape×strides — and sanity-bound it BEFORE any device path,
// so the bridge never forwards a tensor addressing memory it hasn't reasoned
// about. Returns false on non-positive dims, negative strides, or overflow.
inline constexpr int64_t kMaxExtentElems = int64_t(1) << 40;   // ~1e12 elements
inline bool safe_extent_elems(const CaliperTensor& t, int64_t* out) {
    if (t.ndim < 1 || t.ndim > 8) return false;
    int64_t maxidx = 0;
    for (int i = 0; i < t.ndim; ++i) {
        if (t.shape[i] <= 0 || t.strides[i] < 0) return false;
        if (t.strides[i] && t.shape[i] - 1 > (kMaxExtentElems - 1 - maxidx) / t.strides[i]) return false;
        maxidx += (t.shape[i] - 1) * t.strides[i];
    }
    *out = maxidx + 1;
    return true;
}

// A zero extent rejects an invalid shape, stride or element type.
inline uint64_t tensor_extent_bytes(const CaliperTensor& t) {
    int64_t extent = 0;
    return safe_extent_elems(t, &extent) ? uint64_t(extent) * dtype_size(t.dtype) : 0;
}

}  // namespace caliper::device

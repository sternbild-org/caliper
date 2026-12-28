#include "runtime/renderer/tensor_extent.h"

namespace caliper_host {

int tensor_dtype_size(CaliperDType d) {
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

bool tensor_extent_elems(const CaliperTensor& t, int64_t* out) {
    // The bridge rejects larger spans before any device import. CaliperTensor has eight axes.
    constexpr int64_t kMaxExtentElems = int64_t(1) << 40;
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

uint64_t tensor_extent_bytes(const CaliperTensor& t) {
    int64_t extent = 0;
    return tensor_extent_elems(t, &extent) ? uint64_t(extent) * tensor_dtype_size(t.dtype) : 0;
}

}  // namespace caliper_host

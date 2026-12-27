// Convert DLPack offsets to host addresses or native buffer offsets.
#include "dlpack_import.h"

#include "compute/device/device_adapter.h"

#include <stdexcept>
#include <string>

namespace caliper_py {
namespace nb = nanobind;

ParsedCapsule open_capsule(nb::handle cap, const char* what) {
    ParsedCapsule p;
    PyObject* o = cap.ptr();
    if (PyCapsule_IsValid(o, "dltensor")) {
        auto* m = static_cast<DLManagedTensor*>(PyCapsule_GetPointer(o, "dltensor"));
        p.dl = &m->dl_tensor;
        p.managed = m;
    } else if (PyCapsule_IsValid(o, "dltensor_versioned")) {
        auto* m = static_cast<CaliperDLManagedTensorVersioned*>(
            PyCapsule_GetPointer(o, "dltensor_versioned"));
        if (m->version.major > 1)
            throw std::invalid_argument(std::string(what) +
                                        ": unsupported DLPack major version " +
                                        std::to_string(m->version.major));
        p.dl = &m->dl_tensor;
        p.managed = m;
        p.versioned = true;
    } else {
        throw std::invalid_argument(std::string(what) +
                                    ": expected an unconsumed DLPack capsule (tensor.__dlpack__())");
    }
    return p;
}

// Consume the capsule and run the producer's deleter (the core retained
// the buffer or staged the host data during the call).
void consume_capsule(nb::handle cap, const ParsedCapsule& p) {
    PyCapsule_SetName(cap.ptr(), p.versioned ? "used_dltensor_versioned" : "used_dltensor");
    if (!p.managed) return;
    if (p.versioned) {
        auto* m = static_cast<CaliperDLManagedTensorVersioned*>(p.managed);
        if (m->deleter) m->deleter(m);
    } else {
        auto* m = static_cast<DLManagedTensor*>(p.managed);
        if (m->deleter) m->deleter(m);
    }
}

CaliperTensor to_caliper_tensor(const DLTensor& dl, uint64_t extra_offset,
                                uint64_t* out_byte_offset) {
    CaliperTensor t{};
    t.struct_size = sizeof(CaliperTensor);
    if (dl.ndim < 0 || dl.ndim > 8)
        throw std::invalid_argument("view_tensor: ndim must be in [0, 8]");
    if (dl.dtype.lanes != 1)
        throw std::invalid_argument("view_tensor: vector dtypes (lanes != 1) unsupported");
    const int code = dl.dtype.code, bits = dl.dtype.bits;
    if (code == kDLFloat && bits == 32) t.dtype = CALIPER_DT_F32;
    else if (code == kDLFloat && bits == 16) t.dtype = CALIPER_DT_F16;
    else if (code == kDLBfloat && bits == 16) t.dtype = CALIPER_DT_BF16;
    else if (code == kDLInt && bits == 64) t.dtype = CALIPER_DT_I64;
    else if (code == kDLInt && bits == 32) t.dtype = CALIPER_DT_I32;
    else if (code == kDLUInt && bits == 8) t.dtype = CALIPER_DT_U8;
    else
        throw std::invalid_argument("view_tensor: unsupported dtype (code " +
                                    std::to_string(code) + ", bits " + std::to_string(bits) +
                                    "); pass float32 heatmaps or uint8 RGBA images");
    t.ndim = dl.ndim;
    for (int i = 0; i < dl.ndim; ++i) t.shape[i] = dl.shape[i];
    if (dl.strides) {
        for (int i = 0; i < dl.ndim; ++i) t.strides[i] = dl.strides[i];
    } else {
        int64_t s = 1;
        for (int i = dl.ndim - 1; i >= 0; --i) { t.strides[i] = s; s *= dl.shape[i]; }
    }
    t.device_index = dl.device.device_id;
    t.stream = nullptr;
    const uint64_t off = dl.byte_offset + extra_offset;
    auto* adapter = caliper::device::from_dlpack(dl.device.device_type);
    if (adapter && caliper::device::description(adapter->kind())->supports(caliper::device::Export::NativeBuffer)) {
        t.device = adapter->kind();
        t.data = dl.data;               // the MTLBuffer object
        *out_byte_offset = off;
    } else if (dl.device.device_type == caliper::device::dlpack_type(caliper::device::host_kind)) {
        t.device = caliper::device::host_kind;
        t.data = static_cast<char*>(dl.data) + off;
        *out_byte_offset = 0;
    } else {
        throw std::invalid_argument("view_tensor: only host and buffer tensors are supported "
                                    "(DLPack device_type " +
                                    std::to_string((int)dl.device.device_type) + ")");
    }
    return t;
}

}  // namespace caliper_py

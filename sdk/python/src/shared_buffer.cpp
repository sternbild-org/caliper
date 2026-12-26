// Each DLPack capsule holds its own reference to the allocation.
#include "shared_buffer.h"

#include "binding_device.h"

#include <cstring>
#include <stdexcept>

namespace caliper_py {
namespace nb = nanobind;
namespace {

struct BufferCapsuleCtx {
    DLManagedTensor managed{};
    int64_t shape[8] = {0};
    int64_t strides[8] = {0};
    std::shared_ptr<caliper::device::Segment> retained;
};

void buffer_capsule_deleter(DLManagedTensor* m) {
    auto* ctx = static_cast<BufferCapsuleCtx*>(m->manager_ctx);
    delete ctx;
}

void dltensor_capsule_destructor(PyObject* cap) {
    // Only an unconsumed capsule still owns its tensor (the DLPack protocol).
    if (PyCapsule_IsValid(cap, "dltensor")) {
        auto* m = static_cast<DLManagedTensor*>(PyCapsule_GetPointer(cap, "dltensor"));
        if (m && m->deleter) m->deleter(m);
    }
}

}  // namespace

bool dtype_from_name(const std::string& s, DLDataType* dl, CaliperDType* cd, size_t* item) {
    if (s == "float32") { *dl = DLDataType{kDLFloat, 32, 1}; *cd = CALIPER_DT_F32; *item = 4; return true; }
    if (s == "uint8") { *dl = DLDataType{kDLUInt, 8, 1}; *cd = CALIPER_DT_U8; *item = 1; return true; }
    return false;
}

SharedBuffer::SharedBuffer(size_t nbytes) {
    if (!nbytes) throw std::invalid_argument("SharedBuffer needs addressable bytes");
    std::string error;
    buf_ = caliper::device::require_adapter(caliper::device::Export::NativeBuffer).allocate(nbytes, nullptr, error);
    if (!buf_) throw std::runtime_error(error);
    // DLPack exposes the entire allocation before the first producer update.
    std::memset(buf_->host_pointer, 0, nbytes);
    nbytes_ = nbytes;
}

nb::object SharedBuffer::dlpack(const std::string& device, const std::string& dtype,
                                const std::vector<int64_t>& shape) const {
    DLDataType dl{};
    CaliperDType cd;
    size_t item = 0;
    if (!dtype_from_name(dtype, &dl, &cd, &item))
        throw std::invalid_argument("SharedBuffer.dlpack: dtype must be 'float32' or 'uint8'");
    if (shape.size() > 8) throw std::invalid_argument("SharedBuffer.dlpack: ndim > 8");
    size_t n = 1;
    for (int64_t s : shape) {
        if (s < 0) throw std::invalid_argument("SharedBuffer.dlpack: negative dim");
        n *= (size_t)s;
    }
    if (n * item > nbytes_)
        throw std::invalid_argument("SharedBuffer.dlpack: shape exceeds the buffer");
    const bool object = caliper_py::buffer_output(device);
    auto* ctx = new BufferCapsuleCtx();
    ctx->retained = buf_;
    int64_t st = 1;
    for (int i = (int)shape.size() - 1; i >= 0; --i) {
        ctx->shape[i] = shape[i];
        ctx->strides[i] = st;
        st *= shape[i];
    }
    DLTensor& t = ctx->managed.dl_tensor;
    t.data = object ? buf_->data : buf_->host_pointer;
    t.device = DLDevice{static_cast<DLDeviceType>(caliper::device::dlpack_type(
        object ? caliper::device::require_adapter(caliper::device::Export::NativeBuffer).kind() : caliper::device::host_kind)), 0};
    t.ndim = (int)shape.size();
    t.dtype = dl;
    t.shape = ctx->shape;
    t.strides = ctx->strides;
    t.byte_offset = 0;
    ctx->managed.manager_ctx = ctx;
    ctx->managed.deleter = &buffer_capsule_deleter;
    PyObject* cap = PyCapsule_New(&ctx->managed, "dltensor", &dltensor_capsule_destructor);
    if (!cap) {
        buffer_capsule_deleter(&ctx->managed);
        throw nb::python_error();
    }
    return nb::steal(cap);
}

}  // namespace caliper_py

// Object-buffer capsules for the producer. The adapter retains the allocation.
#include "_producer_common.h"
#include "binding_device.h"

namespace {
// The capsule retains the output buffer even for an alias of its host bytes.
struct OutputCtx {
    DLManagedTensor managed{};
    std::vector<int64_t> shape;
    std::vector<int64_t> strides;
    std::unique_ptr<caliper::device::Segment> retained;
};

void output_deleter(DLManagedTensor* m) {
    auto* ctx = static_cast<OutputCtx*>(m->manager_ctx);
    delete ctx;
}

void output_capsule_destructor(PyObject* cap) {
    if (PyCapsule_IsValid(cap, "dltensor")) {   // only an unconsumed capsule owns its tensor
        auto* m = static_cast<DLManagedTensor*>(PyCapsule_GetPointer(cap, "dltensor"));
        if (m && m->deleter) m->deleter(m);
    }
}

nb::object output_capsule(void* buffer, uint64_t byte_offset, bool object, DLDataType dtype,
                          const std::vector<int64_t>& shape) {
    auto& adapter = caliper::device::require_adapter(caliper::device::Export::NativeBuffer);
    std::string error;
    // The runtime validates the output window. Retain its allocation base for DLPack.
    auto view = adapter.wrap_tensor({caliper::device::dlpack_type(adapter.kind()), 0, buffer,
                                     0, sizeof(uint8_t), {}}, error);
    if (!view || (!object && !view->host_pointer)) throw std::runtime_error(error);
    auto* ctx = new OutputCtx();
    ctx->retained = std::move(view);
    ctx->shape = shape;
    ctx->strides.resize(shape.size());
    int64_t stride = 1;
    for (int i = int(shape.size()) - 1; i >= 0; --i) {
        ctx->strides[i] = stride;
        stride *= shape[i];
    }
    DLTensor& t = ctx->managed.dl_tensor;
    t.data = object ? ctx->retained->data : ctx->retained->host_pointer;
    t.device = DLDevice{static_cast<DLDeviceType>(caliper::device::dlpack_type(
        object ? adapter.kind() : caliper::device::host_kind)), 0};
    t.ndim = int(shape.size());
    t.dtype = dtype;
    t.shape = ctx->shape.empty() ? nullptr : ctx->shape.data();
    t.strides = ctx->strides.empty() ? nullptr : ctx->strides.data();
    t.byte_offset = byte_offset;
    ctx->managed.manager_ctx = ctx;
    ctx->managed.deleter = &output_deleter;
    PyObject* cap = PyCapsule_New(&ctx->managed, "dltensor", &output_capsule_destructor);
    if (!cap) {
        output_deleter(&ctx->managed);
        throw nb::python_error();
    }
    return nb::steal(cap);
}

struct Output {
    caliper_producer_output value{};
    const caliper_producer_output& metadata() const { return value; }
    bool native = false;

    nb::object capsule(DLDataType dtype, const std::vector<int64_t>& shape) {
        return output_capsule(value.buffer, value.byte_offset, native, dtype, shape);
    }
};

struct BindingDevice {
    caliper_producer* rt_ = nullptr;
    BindingDevice() {
        caliper_producer_error e{};
        const caliper_producer_status s = caliper_producer_create(nullptr, &rt_, &e);
        if (s != CALIPER_PRODUCER_OK) raise(s, e);
    }
    // A capsule owns an object buffer directly. No registered pool needs a drain.
    void collect() {}
    void lost() {}
    void release_device() {}
    void open(int) {}

    caliper_producer_status import(const std::string& name, const DLTensor* dl, const nb::object&,
                                   uint32_t* handle, caliper_producer_error* error) {
        auto* adapter = caliper::device::from_dlpack(dl->device.device_type);
        if (!adapter || !caliper::device::description(adapter->kind())->supports(caliper::device::Export::NativeBuffer))
            raise(CALIPER_PRODUCER_IMPORT_REFUSED, caliper_codes::kProgramImportRefused,
                  "The tensor " + name + " is not on the buffer device (DLPack device type " +
                      std::to_string(int(dl->device.device_type)) + ").");
        uint32_t dtype = 0, item = 0;
        if (!dtype_of(dl->dtype, &dtype, &item))
            raise(CALIPER_PRODUCER_IMPORT_REFUSED, caliper_codes::kProgramImportRefused,
                  "The tensor " + name + " has an element type that a program cannot read.");
        if (dl->ndim < 0 || dl->ndim > int(CALIPER_PRODUCER_MAX_DIMS))
            raise(CALIPER_PRODUCER_IMPORT_REFUSED, caliper_codes::kProgramImportRefused,
                  "The tensor " + name + " has more than 8 dimensions.");
        int64_t n = 1;
        for (int i = 0; i < dl->ndim; ++i) n *= dl->shape[i];
        if (dl->strides) {
            int64_t expect = 1;
            for (int i = dl->ndim - 1; i >= 0; --i) {
                if (dl->shape[i] != 1 && dl->strides[i] != expect)
                    raise(CALIPER_PRODUCER_IMPORT_REFUSED, caliper_codes::kProgramImportRefused,
                          "The tensor " + name + " is not contiguous, and the runtime never copies a tensor.");
                expect *= dl->shape[i];
            }
        }
        caliper_producer_tensor t{};
        t.name = name.c_str();
        t.buffer = dl->data;
        t.byte_offset = dl->byte_offset;
        t.byte_size = uint64_t(n) * item;
        t.dtype = dtype;
        t.ndim = uint32_t(dl->ndim);
        for (int i = 0; i < dl->ndim; ++i) t.shape[i] = dl->shape[i];
        return caliper_producer_import(rt_, &t, handle, error);
    }

    nb::bytes read_resource(uint32_t program, const std::string& name, caliper_producer_output& o) {
        caliper_producer_error e{};
        const caliper_producer_status s = caliper_producer_read_resource(rt_, program, name.c_str(), &o, &e);
        if (s != CALIPER_PRODUCER_OK) raise(s, e);
        auto& adapter = caliper::device::require_adapter(caliper::device::Export::NativeBuffer);
        std::string reason;
        auto view = adapter.wrap_tensor({caliper::device::dlpack_type(adapter.kind()), 0,
                                         o.buffer, o.byte_offset, o.byte_size, {}}, reason);
        const char* base = view ? static_cast<const char*>(view->host_pointer) : nullptr;
        return nb::bytes(base && o.byte_size ? base : "", base ? size_t(o.byte_size) : 0);
    }

    Output read_output(uint32_t program, const std::string& name, const std::string& device) {
        bool object;
        try {
            object = caliper_py::buffer_output(device);
        } catch (const std::invalid_argument& e) {
            raise(CALIPER_PRODUCER_ARGUMENT, caliper_codes::kProgramOutputMismatch, e.what());
        }
        caliper_producer_output o{};
        caliper_producer_error e{};
        const caliper_producer_status s = caliper_producer_read_output(rt_, program, name.c_str(), &o, &e);
        if (s != CALIPER_PRODUCER_OK) raise(s, e);
        return {o, object};
    }
};

caliper_producer_status prepare_program(const std::string& wgsl, const char* entry, caliper_producer_error* error) {
    return caliper_producer_prepare(nullptr, wgsl.data(), wgsl.size(), entry, error);
}

const char* define_device(nb::module_& m) {
    using namespace caliper::device;
    m.attr("SHARES_CONTEXT") = false;  // a new runtime can take a device of its own
    return description(require_adapter(Export::NativeBuffer).kind())->torch;
}
}  // namespace

#include "_producer_binding.inc"

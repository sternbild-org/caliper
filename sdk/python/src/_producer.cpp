// Tensors and capsules for the producer on CUDA. Every device call of the
// producer runs in the context of the script and on the thread of the model.
#include "_producer_common.h"
#include "compute/device/device_adapter.h"
#include "compute/producer/producer_linux.h"

namespace {
using caliper::device::Allocation;
using caliper::device::DeviceAdapter;
using caliper::device::Kernels;
using caliper::device::Storage;
using caliper::device::TensorView;

struct RegisteredDeviceState {
    DeviceAdapter* adapter;
    std::shared_ptr<Storage> storage;
    std::shared_ptr<Kernels> kernels;
    bool lost = false;
};

struct RegisteredThreadStates {
    std::vector<std::shared_ptr<RegisteredDeviceState>> devices;

    ~RegisteredThreadStates() {
        for (const auto& state : devices) {
            std::string error;
            state->storage->collect(&error);
            state->storage->close(&error);  // storage refuses closure while a capsule holds a lease
        }
    }
};

RegisteredThreadStates& device_states() {
    thread_local RegisteredThreadStates states;
    return states;
}

void collect_stream() {
    for (const auto& state : device_states().devices) {
        std::string error;
        if (!state->lost && !state->storage->collect(&error))
            raise(CALIPER_PRODUCER_REFUSED, caliper_codes::kProgramUnavailable, error);
    }
}

// The facade names the compiler of the framework before the first program.
struct Compiler {
    std::mutex mutex;
    caliper::device::KernelCompiler value;
};

Compiler& compiler() {
    static Compiler chosen;
    return chosen;
}

DeviceAdapter* kernel_adapter(std::string& error) {
    return caliper::device::select(caliper::device::Export::DeviceAddress, error);
}

std::shared_ptr<Kernels> open_kernels(DeviceAdapter& adapter, int ordinal, std::string& error) {
    std::unique_lock<std::mutex> lock(compiler().mutex);
    const auto chosen = compiler().value;
    lock.unlock();
    return adapter.open_kernels(ordinal, chosen, error);
}

std::shared_ptr<RegisteredDeviceState> device_state(int ordinal, DeviceAdapter* adapter = nullptr) {
    std::string error;
    if (!adapter) adapter = kernel_adapter(error);
    if (!adapter) raise(CALIPER_PRODUCER_UNSUPPORTED, caliper_codes::kProgramUnavailable, error);
    collect_stream();
    auto& devices = device_states().devices;
    for (const auto& state : devices) {
        if (state->adapter != adapter || state->storage->device_ordinal() != ordinal) continue;
        // The context of the script does not come back in this process.
        if (state->lost)
            raise(CALIPER_PRODUCER_DEVICE_LOST, caliper_codes::kProgramDeviceLost,
                  std::string("The process lost the GPU device. ") + caliper_producer_linux::kAfterLoss);
        return state;
    }
    auto storage = adapter->open_storage(ordinal, error);
    auto kernels = storage ? open_kernels(*adapter, ordinal, error) : nullptr;
    if (!kernels) raise(CALIPER_PRODUCER_UNSUPPORTED, caliper_codes::kProgramUnavailable, error);
    devices.push_back(std::make_shared<RegisteredDeviceState>(
        RegisteredDeviceState{adapter, std::move(storage), std::move(kernels)}));
    return devices.back();
}

caliper_producer_status prepare_program(const std::string& wgsl, const char* entry, caliper_producer_error* error) {
    std::string reason;
    auto* adapter = kernel_adapter(reason);
    auto kernels = adapter ? open_kernels(*adapter, 0, reason) : nullptr;
    // The compile on the thread of the model reports the reason.
    return kernels ? caliper_producer_linux::prepare(std::move(kernels), wgsl, entry, error)
                   : CALIPER_PRODUCER_UNSUPPORTED;
}

std::shared_ptr<void> retain_capsule(nb::handle capsule) {
    PyObject* object = capsule.ptr();
    Py_INCREF(object);
    return std::shared_ptr<void>(object, [](void* pointer) {
        if (!Py_IsInitialized()) return;
        const PyGILState_STATE state = PyGILState_Ensure();
        Py_DECREF(static_cast<PyObject*>(pointer));
        PyGILState_Release(state);
    });
}

TensorView registered_view(const DLTensor& tensor, DeviceAdapter*& adapter) {
    adapter = caliper::device::from_dlpack(tensor.device.device_type);
    if (!adapter || !adapter->capabilities(tensor.device.device_id).registered_storage)
        raise(CALIPER_PRODUCER_IMPORT_REFUSED, caliper_codes::kProgramImportRefused,
              "The tensor device does not support registered storage.");
    uint32_t dtype = 0, item = 0;
    if (!dtype_of(tensor.dtype, &dtype, &item))
        raise(CALIPER_PRODUCER_IMPORT_REFUSED, caliper_codes::kProgramImportRefused,
              "The tensor has an element type that a program cannot read.");
    if (tensor.ndim < 0 || tensor.ndim > int(CALIPER_PRODUCER_MAX_DIMS) ||
        (tensor.ndim && !tensor.shape))
        raise(CALIPER_PRODUCER_IMPORT_REFUSED, caliper_codes::kProgramImportRefused,
              "The tensor shape is invalid.");
    TensorView view;
    view.data = uint64_t(reinterpret_cast<uintptr_t>(tensor.data));
    view.byte_offset = tensor.byte_offset;
    view.device_ordinal = tensor.device.device_id;
    view.dtype = dtype;
    uint64_t bytes = item;
    for (int axis = 0; axis < tensor.ndim; ++axis) {
        const int64_t extent = tensor.shape[axis];
        if (extent <= 0 || uint64_t(extent) > std::numeric_limits<uint64_t>::max() / bytes)
            raise(CALIPER_PRODUCER_IMPORT_REFUSED, caliper_codes::kProgramImportRefused,
                  "The tensor shape is empty or exceeds the address range.");
        bytes *= uint64_t(extent);
        view.shape.push_back(extent);
        if (tensor.strides) view.strides.push_back(tensor.strides[axis]);
    }
    view.byte_size = bytes;
    return view;
}

// The DLPack deleter releases one lease. The device owner collects retired pages
// after a device drain, outside this deleter.
struct OutputCtx {
    DLManagedTensor managed{};
    std::vector<int64_t> shape;
    std::vector<int64_t> strides;
    std::shared_ptr<Allocation> owner;
};

void output_deleter(DLManagedTensor* managed) {
    delete static_cast<OutputCtx*>(managed->manager_ctx);
}

void output_capsule_destructor(PyObject* capsule) {
    if (PyCapsule_IsValid(capsule, "dltensor")) {
        auto* managed = static_cast<DLManagedTensor*>(PyCapsule_GetPointer(capsule, "dltensor"));
        if (managed && managed->deleter) managed->deleter(managed);
    }
}

nb::object output_capsule(std::shared_ptr<Allocation> owner, uint64_t offset, CaliperDeviceKind kind,
                          DLDataType dtype, const std::vector<int64_t>& shape) {
    if (!owner) raise(CALIPER_PRODUCER_REFUSED, caliper_codes::kProgramOutputMismatch,
                      "The output has no allocation owner.");
    auto context = std::make_unique<OutputCtx>();
    context->owner = std::move(owner);
    context->shape = shape;
    context->strides.resize(shape.size());
    uint64_t elements = 1;
    for (size_t axis = shape.size(); axis-- > 0;) {
        if (shape[axis] < 0 || elements > uint64_t(std::numeric_limits<int64_t>::max()) ||
            (shape[axis] && elements > uint64_t(std::numeric_limits<int64_t>::max()) / uint64_t(shape[axis])))
            raise(CALIPER_PRODUCER_REFUSED, caliper_codes::kProgramOutputMismatch,
                  "The output shape exceeds the address range.");
        context->strides[axis] = int64_t(elements);
        elements *= uint64_t(shape[axis]);
    }
    const uint64_t item = dtype.bits / 8;
    const auto& allocation = context->owner->info();
    if (!item || dtype.lanes != 1 || elements > std::numeric_limits<uint64_t>::max() / item ||
        offset > allocation.allocation_bytes || elements * item > allocation.allocation_bytes - offset)
        raise(CALIPER_PRODUCER_REFUSED, caliper_codes::kProgramOutputMismatch,
              "The output view exceeds its allocation.");
    DLTensor& tensor = context->managed.dl_tensor;
    const bool stream = kind != caliper::device::host_kind;
    tensor.data = stream ? reinterpret_cast<void*>(uintptr_t(allocation.device_base)) : allocation.host_base;
    tensor.device = DLDevice{static_cast<DLDeviceType>(caliper::device::dlpack_type(kind)), stream ? allocation.device_ordinal : 0};
    tensor.ndim = int(shape.size());
    tensor.dtype = dtype;
    tensor.shape = context->shape.empty() ? nullptr : context->shape.data();
    tensor.strides = context->strides.empty() ? nullptr : context->strides.data();
    tensor.byte_offset = offset;
    context->managed.manager_ctx = context.get();
    context->managed.deleter = output_deleter;
    PyObject* capsule = PyCapsule_New(&context->managed, "dltensor", output_capsule_destructor);
    if (!capsule) throw nb::python_error();
    context.release();
    return nb::steal(capsule);
}

struct Output {
    caliper_producer_linux::Output value;
    CaliperDeviceKind kind;
    const caliper_producer_output& metadata() const { return value.metadata; }

    nb::object capsule(DLDataType dtype, const std::vector<int64_t>& shape) {
        return output_capsule(std::move(value.owner), value.metadata.byte_offset, kind, dtype, shape);
    }
};

struct BindingDevice {
    caliper_producer* rt_ = nullptr;
    std::shared_ptr<RegisteredDeviceState> runtime_;
    void collect() { collect_stream(); }
    void lost() { if (runtime_) runtime_->lost = true; }
    void release_device() {
        if (runtime_) {
            std::string error;
            runtime_->storage->collect(&error);
        }
        runtime_.reset();
    }

    void open(int ordinal, DeviceAdapter* adapter = nullptr) {
        if (rt_) {
            if ((adapter && runtime_->adapter != adapter) ||
                (ordinal >= 0 && runtime_->storage->device_ordinal() != ordinal))
                raise(CALIPER_PRODUCER_IMPORT_REFUSED, caliper_codes::kProgramImportRefused,
                      "The tensor is on another device than the runtime.");
            collect_stream();
            return;
        }
        runtime_ = device_state(ordinal >= 0 ? ordinal : 0, adapter);
        caliper_producer_error error{};
        const auto status = caliper_producer_linux::create(runtime_->storage, runtime_->kernels, &rt_, &error);
        if (status != CALIPER_PRODUCER_OK) raise(status, error);
    }

    caliper_producer_status import(const std::string& name, const DLTensor* dl, const nb::object& capsule,
                                   uint32_t* handle, caliper_producer_error* error) {
        DeviceAdapter* adapter;
        auto view = registered_view(*dl, adapter);
        open(view.device_ordinal, adapter);
        return caliper_producer_linux::import_tensor(rt_, name.c_str(), view, retain_capsule(capsule), handle, error);
    }

    nb::bytes read_resource(uint32_t program, const std::string& name, caliper_producer_output& o) {
        caliper_producer_linux::Resource resource;
        caliper_producer_error e{};
        const auto status = caliper_producer_linux::read_resource(rt_, program, name.c_str(), &resource, &e);
        if (status != CALIPER_PRODUCER_OK) raise(status, e);
        o = resource.metadata;
        return nb::bytes(resource.bytes.empty() ? "" : reinterpret_cast<const char*>(resource.bytes.data()),
                       resource.bytes.size());
    }

    Output read_output(uint32_t program, const std::string& name, const std::string& device) {
        const bool stream = device.empty() || device == caliper::device::description(runtime_->adapter->kind())->torch;
        if (!stream && device != caliper::device::description(caliper::device::host_kind)->torch)
            raise(CALIPER_PRODUCER_ARGUMENT, caliper_codes::kProgramOutputMismatch,
                  "The output must use the producer device or its host alias.");
        caliper_producer_linux::Output output;
        caliper_producer_error e{};
        const auto status = caliper_producer_linux::read_output(rt_, program, name.c_str(), &output, &e);
        if (status != CALIPER_PRODUCER_OK) raise(status, e);
        return {std::move(output), stream ? runtime_->adapter->kind() : caliper::device::host_kind};
    }
};

const char* define_device(nb::module_& m) {
    // The runtime works in the context of the framework. One thread owns it, and a lost context stays lost.
    m.attr("SHARES_CONTEXT") = true;
    m.def("set_compiler", [](const std::string& library, int major) {
        std::lock_guard<std::mutex> lock(compiler().mutex);
        compiler().value = {library, major};
    }, nb::arg("library"), nb::arg("major"),
          "Name the run-time compiler of the framework: its file, or '' for the one of the system, and its major version.");
    m.def("collect_stream", &collect_stream, "Drain and release retired allocations on their owner thread.");
    return "";  // The first tensor selects the producer device.
}
}  // namespace

#include "_producer_binding.inc"

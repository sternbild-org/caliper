// Framework allocator hooks and capsules for the Linux producer.
#include "_producer_common.h"
#include "compute/producer/producer_linux.h"
#include "compute/gfx/vulkan_device.h"

namespace {
using caliper::device::Allocation;
using caliper::device::Storage;
using caliper::device::PoolView;

// The graphics runtime needs a registered allocation and ordered reads.
caliper::device::DeviceAdapter& pool_adapter() {
    auto* adapter = caliper::device::stream_adapter();
    if (!adapter)
        raise(CALIPER_PRODUCER_UNSUPPORTED, caliper_codes::kProgramUnavailable,
              "No stream device is available.");
    return *adapter;
}

struct StreamDeviceState {
    std::shared_ptr<Storage> storage;
    std::shared_ptr<caliper_gfx::VulkanDevice> device;
    bool lost = false;
};

struct StreamPoolState;
void check_stream_pool_errors();

struct StreamThreadStates {
    std::vector<std::shared_ptr<StreamDeviceState>> devices;
    std::vector<std::shared_ptr<StreamPoolState>> pools;

    ~StreamThreadStates() {
        for (const auto& state : devices) {
            std::string error;
            state->storage->collect(&error);
            state->storage->close(&error);  // storage refuses closure while a capsule holds a lease
        }
    }
};

StreamThreadStates& stream_states() {
    thread_local StreamThreadStates states;
    return states;
}

void collect_stream() {
    for (const auto& state : stream_states().devices) {
        std::string error;
        if (!state->storage->collect(&error))
            raise(CALIPER_PRODUCER_REFUSED, caliper_codes::kProgramUnavailable, error);
    }
    check_stream_pool_errors();
}

std::shared_ptr<StreamDeviceState> stream_state(int ordinal) {
    collect_stream();
    auto& devices = stream_states().devices;
    const auto previous = std::find_if(devices.begin(), devices.end(), [ordinal](const auto& state) {
        return state->storage->device_ordinal() == ordinal;
    });
    if (previous != devices.end() && !(*previous)->lost) return *previous;
    std::string error;
    // Host allocations survive device loss. Existing pools keep their original device.
    auto* adapter = &pool_adapter();
    auto storage = previous == devices.end() ? adapter->open_storage(ordinal, error) : (*previous)->storage;
    if (!storage) raise(CALIPER_PRODUCER_UNSUPPORTED, caliper_codes::kProgramUnavailable, error);
    auto device = caliper_gfx::make_vulkan_device(storage->uuid(), &error);
    if (!device) raise(CALIPER_PRODUCER_UNSUPPORTED, caliper_codes::kProgramUnavailable, error);
    auto state = std::make_shared<StreamDeviceState>();
    state->storage = std::move(storage);
    state->device = std::move(device);
    if (previous == devices.end()) devices.push_back(state);
    else *previous = state;
    return state;
}

// PyTorch owns its allocator and private pool while their tensors remain live.
// These callbacks have static addresses. The registry has no finalizer because
// PyTorch can call free after Python starts module teardown.
struct StreamPoolState {
    std::shared_ptr<StreamDeviceState> stream;
    std::thread::id thread = std::this_thread::get_id();
    std::string error;
    bool active = false;
};

struct StreamPoolAllocation {
    std::shared_ptr<Allocation> owner;
    std::shared_ptr<StreamPoolState> pool;
    uint64_t requested_bytes = 0;
    int ordinal = -1;
};

struct StreamPoolRegistry {
    std::mutex mutex;
    std::map<uint64_t, StreamPoolAllocation> allocations;
    std::vector<std::weak_ptr<StreamPoolState>> pools;
    std::string error;
    std::atomic<bool> lost_error{false};
};

StreamPoolRegistry& stream_pool_registry() {
    static auto* registry = new StreamPoolRegistry();
    return *registry;
}

void pool_failure(const std::shared_ptr<StreamPoolState>& state, const char* error) noexcept {
    auto& registry = stream_pool_registry();
    try {
        std::lock_guard<std::mutex> lock(registry.mutex);
        std::string& target = state ? state->error : registry.error;
        if (target.empty()) target = error;
    } catch (...) {
        registry.lost_error.store(true, std::memory_order_relaxed);
    }
}

void check_stream_pool_errors() {
    std::string error;
    auto& registry = stream_pool_registry();
    {
        std::lock_guard<std::mutex> lock(registry.mutex);
        error = registry.error;
        if (error.empty() && registry.lost_error.load(std::memory_order_relaxed))
            error = "The stream pool callback could not record its error.";
        for (auto it = registry.pools.begin(); it != registry.pools.end();) {
            if (auto pool = it->lock()) {
                if (error.empty() && pool->thread == std::this_thread::get_id()) error = pool->error;
                ++it;
            } else {
                it = registry.pools.erase(it);
            }
        }
    }
    if (!error.empty()) raise(CALIPER_PRODUCER_IMPORT_REFUSED, caliper_codes::kProgramImportRefused, error);
}

void* stream_pool_allocate(size_t bytes, int ordinal, void*) noexcept {
    std::shared_ptr<StreamPoolState> state;
    try {
        auto& scopes = stream_states().pools;
        if (scopes.empty()) throw std::runtime_error("The stream pool allocation has no active owner thread.");
        state = scopes.back();
        if (state->stream->lost) throw std::runtime_error("The stream pool lost its Vulkan device. Create a new pool.");
        if (!state->active || state->thread != std::this_thread::get_id() ||
            state->stream->storage->device_ordinal() != ordinal)
            throw std::runtime_error("The stream pool allocation uses another thread or device.");
        if (!bytes || bytes > uint64_t(std::numeric_limits<int64_t>::max()))
            throw std::runtime_error("The stream pool allocation size is invalid.");
        {
            auto& registry = stream_pool_registry();
            std::lock_guard<std::mutex> lock(registry.mutex);
            if (!state->error.empty() || !registry.error.empty()) return nullptr;
        }
        std::string error;
        auto owner = caliper_producer_linux::allocate_pool(*state->stream->storage, state->stream->device, bytes, &error);
        if (!owner) throw std::runtime_error(error);
        auto& registry = stream_pool_registry();
        std::lock_guard<std::mutex> lock(registry.mutex);
        const uint64_t address = owner->info().device_base;
        if (!registry.allocations.emplace(address, StreamPoolAllocation{std::move(owner), state, bytes, ordinal}).second)
            throw std::runtime_error("The stream pool returned an allocation address that is still live.");
        return reinterpret_cast<void*>(uintptr_t(address));
    } catch (const std::exception& error) {
        pool_failure(state, error.what());
    } catch (...) {
        pool_failure(state, "The stream pool allocation failed.");
    }
    return nullptr;
}

void stream_pool_free(void* pointer, size_t bytes, int ordinal, void*) noexcept {
    if (!pointer) return;
    std::shared_ptr<StreamPoolState> state;
    try {
        std::shared_ptr<Allocation> retired;
        auto& registry = stream_pool_registry();
        {
            std::lock_guard<std::mutex> lock(registry.mutex);
            auto allocation = registry.allocations.find(uint64_t(reinterpret_cast<uintptr_t>(pointer)));
            if (allocation == registry.allocations.end())
                throw std::runtime_error("The stream pool free references an unknown allocation.");
            state = allocation->second.pool;
            if (allocation->second.requested_bytes != bytes || allocation->second.ordinal != ordinal)
                throw std::runtime_error("The stream pool free has the wrong size or device.");
            retired = std::move(allocation->second.owner);
            registry.allocations.erase(allocation);
        }
        // The Storage deleter queues this lease. Only collect on the owner
        // thread can drain stream and release its Vulkan and stream allocation.
        retired.reset();
    } catch (const std::exception& error) {
        pool_failure(state, error.what());
    } catch (...) {
        pool_failure(state, "The stream pool free failed.");
    }
}

class StreamPool {
public:
    explicit StreamPool(int ordinal) : state_(std::make_shared<StreamPoolState>()) {
        state_->stream = stream_state(ordinal);
        auto& registry = stream_pool_registry();
        std::lock_guard<std::mutex> lock(registry.mutex);
        registry.pools.emplace_back(state_);
    }

    std::pair<uintptr_t, uintptr_t> functions() const {
        check_thread();
        return {reinterpret_cast<uintptr_t>(&stream_pool_allocate), reinterpret_cast<uintptr_t>(&stream_pool_free)};
    }

    void begin() {
        check_thread();
        check_stream_pool_errors();
        if (state_->active)
            raise(CALIPER_PRODUCER_ARGUMENT, caliper_codes::kProgramImportRefused,
                  "The stream pool scope is already active.");
        stream_states().pools.push_back(state_);
        state_->active = true;
    }

    void end() {
        check_thread();
        auto& scopes = stream_states().pools;
        if (!state_->active || scopes.empty() || scopes.back() != state_)
            raise(CALIPER_PRODUCER_ARGUMENT, caliper_codes::kProgramImportRefused,
                  "The stream pool scopes must close in reverse order.");
        state_->active = false;
        scopes.pop_back();
        check_stream_pool_errors();
    }

    void check() const {
        check_thread();
        check_stream_pool_errors();
    }

private:
    void check_thread() const {
        if (state_->thread != std::this_thread::get_id())
            raise(CALIPER_PRODUCER_ARGUMENT, caliper_codes::kProgramImportRefused,
                  "The stream pool scope belongs to another thread.");
    }

    std::shared_ptr<StreamPoolState> state_;
};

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

PoolView stream_view(const DLTensor& tensor) {
    if (tensor.device.device_type != caliper::device::dlpack_type(pool_adapter().kind()))
        raise(CALIPER_PRODUCER_IMPORT_REFUSED, caliper_codes::kProgramImportRefused,
              "The tensor is not on a stream device.");
    uint32_t dtype = 0, item = 0;
    if (!dtype_of(tensor.dtype, &dtype, &item))
        raise(CALIPER_PRODUCER_IMPORT_REFUSED, caliper_codes::kProgramImportRefused,
              "The tensor has an element type that a program cannot read.");
    if (tensor.ndim < 0 || tensor.ndim > int(CALIPER_PRODUCER_MAX_DIMS) ||
        (tensor.ndim && !tensor.shape))
        raise(CALIPER_PRODUCER_IMPORT_REFUSED, caliper_codes::kProgramImportRefused,
              "The tensor shape is invalid.");
    PoolView view;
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

nb::object stream_capsule_of(nb::object tensor) {
    if (tensor_of_capsule(tensor)) return tensor;
    if (nb::hasattr(tensor, "detach")) tensor = tensor.attr("detach")();
    if (!nb::hasattr(tensor, "__dlpack__"))
        raise(CALIPER_PRODUCER_ARGUMENT, caliper_codes::kProgramImportRefused,
              "The input is not a tensor or an unconsumed DLPack capsule.");
    nb::object capsule = tensor.attr("__dlpack__")();
    if (!tensor_of_capsule(capsule))
        raise(CALIPER_PRODUCER_ARGUMENT, caliper_codes::kProgramImportRefused,
              "The tensor did not export an unconsumed DLPack capsule.");
    return capsule;
}

uint64_t stream_generation(nb::object tensor) {
    nb::object capsule = stream_capsule_of(std::move(tensor));
    PoolView view = stream_view(*tensor_of_capsule(capsule));
    auto state = stream_state(view.device_ordinal);
    caliper::device::PoolImport imported;
    std::string error;
    if (!state->storage->resolve(view, retain_capsule(capsule),
                                state->device->properties.limits.minStorageBufferOffsetAlignment,
                                &imported, &error))
        raise(CALIPER_PRODUCER_IMPORT_REFUSED, caliper_codes::kProgramImportRefused, error);
    return imported.owner->info().generation;
}

// The DLPack deleter releases one lease. The device owner collects retired pages
// after a stream drain, outside this deleter.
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

nb::object output_capsule(std::shared_ptr<Allocation> owner, uint64_t offset, bool stream,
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
    tensor.data = stream ? reinterpret_cast<void*>(uintptr_t(allocation.device_base)) : allocation.host_base;
    tensor.device = DLDevice{static_cast<DLDeviceType>(caliper::device::dlpack_type(
        stream ? pool_adapter().kind() : caliper::device::host_kind)), stream ? allocation.device_ordinal : 0};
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

nb::object stream_empty(const std::vector<int64_t>& shape, std::string dtype, int ordinal) {
    if (dtype.rfind("torch.", 0) == 0) dtype.erase(0, 6);
    struct Type { const char* name; uint8_t code, bits; } const types[] = {
        {"float32", kDLFloat, 32}, {"float16", kDLFloat, 16}, {"bfloat16", kDLBfloat, 16},
        {"int32", kDLInt, 32}, {"uint32", kDLUInt, 32}, {"int64", kDLInt, 64},
        {"uint8", kDLUInt, 8}, {"uint16", kDLUInt, 16}};
    DLDataType element{};
    for (const auto& type : types)
        if (dtype == type.name) element = DLDataType{type.code, type.bits, 1};
    if (!element.bits || shape.size() > CALIPER_PRODUCER_MAX_DIMS)
        raise(CALIPER_PRODUCER_ARGUMENT, caliper_codes::kProgramImportRefused,
              "The stream holder dtype or shape is unsupported.");
    uint64_t bytes = element.bits / 8;
    for (int64_t extent : shape) {
        if (extent <= 0 || uint64_t(extent) > uint64_t(std::numeric_limits<int64_t>::max()) / bytes)
            raise(CALIPER_PRODUCER_ARGUMENT, caliper_codes::kProgramImportRefused,
                  "The stream holder shape is empty or exceeds the address range.");
        bytes *= uint64_t(extent);
    }
    auto state = stream_state(ordinal);
    std::string error;
    auto owner = state->storage->allocate(bytes, state->device->host_alignment, &error);
    if (!owner) raise(CALIPER_PRODUCER_IMPORT_REFUSED, caliper_codes::kProgramImportRefused, error);
    return output_capsule(std::move(owner), 0, true, element, shape);
}


struct Output {
    caliper_producer_linux::Output value;
    bool native = false;
    const caliper_producer_output& metadata() const { return value.metadata; }

    nb::object capsule(DLDataType dtype, const std::vector<int64_t>& shape) {
        return output_capsule(std::move(value.owner), value.metadata.byte_offset, native, dtype, shape);
    }
};

struct BindingDevice {
    caliper_producer* rt_ = nullptr;
    std::shared_ptr<StreamDeviceState> stream_;
    void collect() { collect_stream(); }
    void lost() { if (stream_) stream_->lost = true; }
    void release_device() {
        if (stream_) {
            std::string error;
            stream_->storage->collect(&error);
        }
        stream_.reset();
    }

    void open(int ordinal) {
        if (rt_) {
            if (ordinal >= 0 && stream_->storage->device_ordinal() != ordinal)
                raise(CALIPER_PRODUCER_IMPORT_REFUSED, caliper_codes::kProgramImportRefused,
                      "The tensor is on another stream device than the runtime.");
            collect_stream();
            return;
        }
        stream_ = stream_state(ordinal >= 0 ? ordinal : 0);
        caliper_producer_error error{};
        const auto status = caliper_producer_linux::create(stream_->storage, stream_->device, &rt_, &error);
        if (status != CALIPER_PRODUCER_OK) raise(status, error);
    }

    caliper_producer_status import(const std::string& name, const DLTensor* dl, const nb::object& capsule,
                                   uint32_t* handle, caliper_producer_error* error) {
        auto view = stream_view(*dl);
        open(view.device_ordinal);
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
        const bool stream = device.empty() || device == caliper::device::descriptor(pool_adapter().kind()).torch;
        if (!stream && device != caliper::device::descriptor(caliper::device::host_kind).torch)
            raise(CALIPER_PRODUCER_ARGUMENT, caliper_codes::kProgramOutputMismatch,
                  "The output must use the producer device or its host alias.");
        caliper_producer_linux::Output output;
        caliper_producer_error e{};
        const auto status = caliper_producer_linux::read_output(rt_, program, name.c_str(), &output, &e);
        if (status != CALIPER_PRODUCER_OK) raise(status, e);
        return {std::move(output), stream};
    }
};

const char* define_device(nb::module_& m) {
    m.def("stream_empty", &stream_empty, nb::arg("shape"), nb::arg("dtype"), nb::arg("device_index") = 0,
          "Allocate a stream holder that the Linux producer can import in place.");
    m.def("stream_generation", &stream_generation, nb::arg("tensor"),
          "Validate a stream view and return its allocation generation.");
    m.def("collect_stream", &collect_stream, "Drain and release retired allocations on their owner thread.");
    nb::class_<StreamPool>(m, "_StreamPool")
        .def(nb::init<int>(), nb::arg("device_index"))
        .def("functions", &StreamPool::functions)
        .def("begin", &StreamPool::begin)
        .def("end", &StreamPool::end)
        .def("check", &StreamPool::check);
    return "";  // defer the device probe until the first output request
}
}  // namespace

#include "_producer_binding.inc"

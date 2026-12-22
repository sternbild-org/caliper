#include "compute/device/cuda/cuda_storage.h"
#include "compute/device/cuda/cuda_driver.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <mutex>
#include <thread>
#include <utility>

#if defined(__linux__)
#include <unistd.h>
#endif

namespace caliper_producer_linux {
namespace {

bool fail(std::string* error, std::string message) {
    if (error) *error = std::move(message);
    return false;
}

bool add(uint64_t a, uint64_t b, uint64_t* out) {
    if (b > std::numeric_limits<uint64_t>::max() - a) return false;
    *out = a + b;
    return true;
}

bool multiply(uint64_t a, uint64_t b, uint64_t* out) {
    if (a && b > std::numeric_limits<uint64_t>::max() / a) return false;
    *out = a * b;
    return true;
}

bool power_of_two(uint64_t value) { return value && !(value & (value - 1)); }

uint32_t element_bytes(uint32_t dtype) {
    switch (dtype) {
        case CALIPER_PRODUCER_U8: return 1;
        case CALIPER_PRODUCER_F16:
        case CALIPER_PRODUCER_BF16:
        case CALIPER_PRODUCER_U16: return 2;
        case CALIPER_PRODUCER_F32:
        case CALIPER_PRODUCER_I32:
        case CALIPER_PRODUCER_U32: return 4;
        case CALIPER_PRODUCER_I64: return 8;
        default: return 0;
    }
}

namespace cu = caliper_host::cudadrv;

bool cuda_ok(const cu::HostApi& driver, cu::CUresult result, const char* operation, std::string* error) {
    if (result == cu::CUDA_SUCCESS) return true;
    const char* name = nullptr;
    driver.cuGetErrorName(result, &name);
    return fail(error, std::string(operation) + " failed with " +
                       (name ? name : std::to_string(result)) + ".");
}

class CurrentContext {
public:
    CurrentContext(const cu::HostApi& driver, cu::CUcontext context, std::string* error) : driver_(driver) {
        active_ = cuda_ok(driver_, driver_.cuCtxPushCurrent(context), "cuCtxPushCurrent", error);
    }
    ~CurrentContext() {
        if (active_) {
            cu::CUcontext previous = nullptr;
            driver_.cuCtxPopCurrent(&previous);
        }
    }
    explicit operator bool() const { return active_; }

private:
    const cu::HostApi& driver_;
    bool active_ = false;
};

}  // namespace

bool validate_cuda_view(const AllocationInfo& allocation, const PoolView& view,
                        uint64_t binding_alignment, ViewRange* range, std::string* error) {
    if (range) *range = {};
    if (!range || (bool(allocation.host_base) == bool(allocation.segment)) ||
        !allocation.device_base || !allocation.allocation_bytes ||
        !allocation.generation || allocation.device_ordinal < 0)
        return fail(error, "The CUDA allocation descriptor is invalid.");
    if (view.device_ordinal != allocation.device_ordinal)
        return fail(error, "The tensor uses another CUDA device.");
    if (view.generation && view.generation != allocation.generation)
        return fail(error, "The tensor allocation generation changed.");
    const uint32_t bytes = element_bytes(view.dtype);
    if (!bytes) return fail(error, "The tensor element type is unsupported.");
    if (view.shape.size() > CALIPER_PRODUCER_MAX_DIMS ||
        (!view.strides.empty() && view.strides.size() != view.shape.size()))
        return fail(error, "The tensor shape or strides are invalid.");
    uint64_t elements = 1;
    for (size_t axis = view.shape.size(); axis-- > 0;) {
        if (view.shape[axis] <= 0)
            return fail(error, "The tensor shape contains an empty or negative axis.");
        if (!view.strides.empty()) {
            if (view.strides[axis] < 0 ||
                (view.shape[axis] > 1 && uint64_t(view.strides[axis]) != elements))
                return fail(error, "The tensor is not contiguous.");
        }
        if (!multiply(elements, uint64_t(view.shape[axis]), &elements))
            return fail(error, "The tensor shape exceeds the address range.");
    }
    uint64_t logical_bytes = 0;
    if (!multiply(elements, bytes, &logical_bytes) || view.byte_size != logical_bytes)
        return fail(error, "The tensor byte size does not match its shape and element type.");
    uint64_t address = 0, allocation_end = 0, host_end = 0;
    if (!add(view.data, view.byte_offset, &address) ||
        !add(allocation.device_base, allocation.allocation_bytes, &allocation_end) ||
        (allocation.host_base &&
         !add(uint64_t(reinterpret_cast<uintptr_t>(allocation.host_base)), allocation.allocation_bytes, &host_end)) ||
        address < allocation.device_base || address >= allocation_end)
        return fail(error, "The tensor address is outside the owned allocation.");
    (void)host_end;
    const uint64_t offset = address - allocation.device_base;
    if (!power_of_two(binding_alignment))
        return fail(error, "The storage binding alignment is invalid.");
    const uint64_t required_alignment = std::max<uint64_t>(binding_alignment, std::max<uint32_t>(4, bytes));
    if (offset % required_alignment || address % bytes)
        return fail(error, "The tensor offset does not meet storage binding alignment.");
    uint64_t binding_bytes = logical_bytes;
    if (bytes < 4) {
        if (!add(logical_bytes, 3, &binding_bytes))
            return fail(error, "The packed tensor size exceeds the address range.");
        binding_bytes &= ~uint64_t(3);
    }
    if (binding_bytes > allocation.allocation_bytes - offset)
        return fail(error, "The tensor or its final packed word exceeds the owned allocation.");
    *range = {offset, logical_bytes, binding_bytes, elements};
    return true;
}

struct CudaStorage::Impl {
    const cu::HostApi* driver = nullptr;
    cu::CUdevice device = 0;
    cu::CUcontext context = nullptr;
    int ordinal = -1;
    std::array<uint8_t, 16> uuid{};
    std::thread::id thread = std::this_thread::get_id();
    struct AllocationRecord {
        std::weak_ptr<CudaAllocation> owner;
        uint64_t bytes = 0;
        uint64_t generation = 0;
    };
    std::map<uint64_t, AllocationRecord> allocations;
    uint64_t next_generation = 1;
    mutable std::mutex retired_mutex;
    CudaAllocation* retired = nullptr;
    uint64_t retired_bytes = 0;
    bool closed = false;
};

CudaAllocation::CudaAllocation(AllocationInfo info, std::shared_ptr<CudaStorage> storage)
    : info_(std::move(info)), storage_(std::move(storage)) {}

CudaStorage::CudaStorage(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

CudaStorage::~CudaStorage() {
    // A live or queued allocation retains this object. Only an empty owner reaches destruction.
    if (impl_->context) impl_->driver->cuDevicePrimaryCtxRelease(impl_->device);
}

std::shared_ptr<CudaStorage> CudaStorage::create(int device_ordinal, std::string* error) {
    if (device_ordinal < 0) {
        fail(error, "The CUDA device ordinal is invalid.");
        return {};
    }
    const cu::HostApi& driver = cu::host_api();
    if (!driver.ok) {
        fail(error, "The CUDA driver does not provide the required host memory functions.");
        return {};
    }
    auto impl = std::make_unique<Impl>();
    impl->driver = &driver;
    impl->ordinal = device_ordinal;
    if (!cuda_ok(driver, driver.cuDeviceGet(&impl->device, device_ordinal), "cuDeviceGet", error)) return {};
    if (!cu::query_device(device_ordinal).registered_storage) {
        fail(error, "The CUDA device does not support the registered host memory contract.");
        return {};
    }
    cu::CUuuid uuid{};
    if (!cuda_ok(driver, driver.cuDeviceGetUuid(&uuid, impl->device), "cuDeviceGetUuid", error)) return {};
    std::memcpy(impl->uuid.data(), uuid.bytes, impl->uuid.size());
    if (!cuda_ok(driver, driver.cuDevicePrimaryCtxRetain(&impl->context, impl->device),
                 "cuDevicePrimaryCtxRetain", error)) return {};
    return std::shared_ptr<CudaStorage>(new CudaStorage(std::move(impl)));
}

namespace {
struct Mapping final : caliper::device::PoolMapping {
    const cu::HostApi& driver;
    cu::CUcontext context;
    cu::CUexternalMemory memory{};
    cu::CUdeviceptr pointer{};
    cu::CUexternalSemaphore ready{}, done{};

    Mapping(const cu::HostApi& api, cu::CUcontext ctx) : driver(api), context(ctx) {}
    ~Mapping() override {
        CurrentContext active(driver, context, nullptr);
        if (!active) return;
        if (pointer) driver.cuMemFree(pointer);
        if (memory) driver.cuDestroyExternalMemory(memory);
        if (ready) driver.cuDestroyExternalSemaphore(ready);
        if (done) driver.cuDestroyExternalSemaphore(done);
    }
    uint64_t address() const override { return pointer; }
    bool drain() override {
        CurrentContext active(driver, context, nullptr);
        return active && driver.cuCtxSynchronize() == cu::CUDA_SUCCESS;
    }
    bool acquire(std::string* error) override {
        CurrentContext active(driver, context, error);
        cu::ExternalSemaphoreWaitParams wait{};
        return active && cuda_ok(driver, driver.cuWaitExternalSemaphoresAsync(&ready, &wait, 1, nullptr),
                                "cuWaitExternalSemaphoresAsync", error) &&
               cuda_ok(driver, driver.cuCtxSynchronize(), "cuCtxSynchronize", error);
    }
    bool release(std::string* error) override {
        CurrentContext active(driver, context, error);
        cu::ExternalSemaphoreSignalParams signal{};
        return active && cuda_ok(driver, driver.cuSignalExternalSemaphoresAsync(&done, &signal, 1, nullptr),
                                 "cuSignalExternalSemaphoresAsync", error);
    }
    bool event(int& fd, cu::CUexternalSemaphore* out, std::string* error) {
        cu::ExternalSemaphoreHandleDesc desc{};
        desc.type = cu::kExtSemHandleTypeOpaqueFd;
        desc.handle.fd = fd;
        if (!cuda_ok(driver, driver.cuImportExternalSemaphore(out, &desc), "cuImportExternalSemaphore", error))
            return false;
        fd = -1;
        return true;
    }
};
}  // namespace

std::unique_ptr<caliper::device::PoolMapping> CudaStorage::import_pool(
        caliper::device::PoolExport handles, std::string* error) {
    if (!check_thread(error)) return {};
    const auto& driver = cu::host_api();
    cu::CUcontext current{};
    if (!driver.ok || driver.cuCtxGetCurrent(&current) || !current || current != impl_->context) {
        if (error) *error = "The pool needs its device's current primary context.";
        return {};
    }
    auto result = std::make_unique<Mapping>(driver, current);
    cu::ExternalMemoryHandleDesc desc{};
    desc.type = cu::kExtMemHandleTypeOpaqueFd;
    desc.handle.fd = handles.memory;
    desc.size = handles.allocation_bytes;
    if (!cuda_ok(driver, driver.cuImportExternalMemory(&result->memory, &desc), "cuImportExternalMemory", error))
        return {};
    handles.memory = -1;
    cu::ExternalMemoryBufferDesc mapping{};
    mapping.size = handles.buffer_bytes;
    if (!cuda_ok(driver, driver.cuExternalMemoryGetMappedBuffer(&result->pointer, result->memory, &mapping),
                 "cuExternalMemoryGetMappedBuffer", error) ||
        !result->event(handles.ready, &result->ready, error) ||
        !result->event(handles.done, &result->done, error)) return {};
    return result;
}

int CudaStorage::device_ordinal() const { return impl_->ordinal; }
const std::array<uint8_t, 16>& CudaStorage::uuid() const { return impl_->uuid; }

bool CudaStorage::check_thread(std::string* error) const {
    if (std::this_thread::get_id() != impl_->thread)
        return fail(error, "The CUDA storage call must use its owner thread.");
    if (impl_->closed) return fail(error, "The CUDA storage owner is closed.");
    return true;
}

bool CudaStorage::range_available(uint64_t cuda_base, uint64_t bytes, std::string* error) const {
    uint64_t end = 0;
    if (!cuda_base || !bytes || bytes > std::numeric_limits<size_t>::max() ||
        !add(cuda_base, bytes, &end))
        return fail(error, "The CUDA allocation range is invalid.");
    auto next = impl_->allocations.lower_bound(cuda_base);
    if (next != impl_->allocations.end() && next->first < end)
        return fail(error, "The CUDA allocation overlaps an existing allocation owner.");
    if (next != impl_->allocations.begin()) {
        auto previous = next;
        --previous;
        uint64_t previous_end = 0;
        if (!add(previous->first, previous->second.bytes, &previous_end) || previous_end > cuda_base)
            return fail(error, "The CUDA allocation overlaps an existing allocation owner.");
    }
    return true;
}

std::shared_ptr<Allocation> CudaStorage::allocate(uint64_t logical_bytes, uint64_t host_alignment,
                                                   std::string* error) {
    if (!check_thread(error) || !collect(error)) return {};
#if defined(__linux__)
    const long page_size = sysconf(_SC_PAGESIZE);
    if (!logical_bytes || !power_of_two(host_alignment) || page_size <= 0 ||
        !power_of_two(uint64_t(page_size))) {
        fail(error, "The CUDA host allocation size or alignment is invalid.");
        return {};
    }
    const uint64_t alignment = std::max(host_alignment, uint64_t(page_size));
    uint64_t allocation_bytes = 0;
    if (!add(logical_bytes, alignment - 1, &allocation_bytes) ||
        (allocation_bytes &= ~(alignment - 1)) > std::numeric_limits<size_t>::max() ||
        alignment > std::numeric_limits<size_t>::max() || !impl_->next_generation) {
        fail(error, "The CUDA host allocation exceeds the address range.");
        return {};
    }
    void* host = nullptr;
    if (posix_memalign(&host, size_t(alignment), size_t(allocation_bytes)) != 0) {
        fail(error, "The CUDA host allocation failed.");
        return {};
    }
    std::unique_ptr<void, decltype(&std::free)> host_guard(host, &std::free);
    std::memset(host, 0, size_t(allocation_bytes));
    AllocationInfo info{host, 0, allocation_bytes, impl_->next_generation++, impl_->ordinal, impl_->uuid};
    auto* raw = new CudaAllocation(info, shared_from_this());
    host_guard.release();
    auto allocation = std::shared_ptr<CudaAllocation>(raw,
        [](CudaAllocation* value) { value->storage_->retire(value); });
    CurrentContext current(*impl_->driver, impl_->context, error);
    if (!current) return {};
    // CU_MEMHOSTREGISTER_DEVICEMAP supplies the CUDA alias of these owned pages.
    if (!cuda_ok(*impl_->driver,
                 impl_->driver->cuMemHostRegister(host, size_t(allocation_bytes), cu::kMemHostRegisterDeviceMap),
                 "cuMemHostRegister", error)) {
        return {};
    }
    allocation->registered_ = true;
    cu::CUdeviceptr pointer = 0;
    if (!cuda_ok(*impl_->driver, impl_->driver->cuMemHostGetDevicePointer(&pointer, host, 0),
                 "cuMemHostGetDevicePointer", error)) return {};
    uint64_t end = 0;
    if (!pointer || !add(uint64_t(pointer), allocation_bytes, &end)) {
        fail(error, "The CUDA alias exceeds the address range.");
        return {};
    }
    allocation->info_.device_base = uint64_t(pointer);
    if (!range_available(uint64_t(pointer), allocation_bytes, error)) return {};
    impl_->allocations.emplace(uint64_t(pointer),
                               Impl::AllocationRecord{allocation, allocation_bytes, allocation->info_.generation});
    return allocation;
#else
    (void)logical_bytes;
    (void)host_alignment;
    fail(error, "Registered producer storage requires Linux.");
    return {};
#endif
}

std::shared_ptr<Allocation> CudaStorage::register_segment(uint64_t cuda_base, uint64_t bytes,
                                                          std::shared_ptr<PoolSegment> segment,
                                                          std::string* error) {
    if (!check_thread(error) || !collect(error)) return {};
    if (!segment) {
        fail(error, "The CUDA pool segment owner is null.");
        return {};
    }
    if (!range_available(cuda_base, bytes, error)) return {};
    if (!impl_->next_generation) {
        fail(error, "The CUDA allocation generation exceeds its range.");
        return {};
    }
    AllocationInfo info{nullptr, cuda_base, bytes, impl_->next_generation++, impl_->ordinal,
                            impl_->uuid, std::move(segment)};
    auto allocation = std::shared_ptr<CudaAllocation>(new CudaAllocation(std::move(info), shared_from_this()),
        [](CudaAllocation* value) { value->storage_->retire(value); });
    impl_->allocations.emplace(cuda_base, Impl::AllocationRecord{allocation, bytes, allocation->info_.generation});
    return allocation;
}

bool CudaStorage::resolve(const PoolView& view, std::shared_ptr<void> retained_capsule,
                         uint64_t binding_alignment, PoolImport* imported, std::string* error) {
    if (imported) *imported = {};
    if (!check_thread(error)) return false;
    if (!imported || !retained_capsule)
        return fail(error, "A CUDA import must retain its DLPack capsule.");
    uint64_t address = 0;
    if (!add(view.data, view.byte_offset, &address))
        return fail(error, "The tensor address exceeds the address range.");
    auto found = impl_->allocations.upper_bound(address);
    if (found == impl_->allocations.begin())
        return fail(error, "The CUDA allocation has no registered producer owner.");
    --found;
    auto owner = found->second.owner.lock();
    if (!owner) return fail(error, "The CUDA allocation has no live producer owner.");
    ViewRange range;
    if (!validate_cuda_view(owner->info(), view, binding_alignment, &range, error)) return false;
    *imported = {std::move(owner), std::move(retained_capsule), view, range};
    imported->view.generation = imported->owner->info().generation;
    return true;
}

bool CudaStorage::synchronize(std::string* error) {
    if (!check_thread(error)) return false;
    CurrentContext current(*impl_->driver, impl_->context, error);
    return current && cuda_ok(*impl_->driver, impl_->driver->cuCtxSynchronize(), "cuCtxSynchronize", error);
}

void CudaStorage::retire(CudaAllocation* allocation) noexcept {
    std::lock_guard<std::mutex> lock(impl_->retired_mutex);
    allocation->retired_next_ = impl_->retired;
    impl_->retired = allocation;
    impl_->retired_bytes += allocation->info_.allocation_bytes;
}

bool CudaStorage::collect(std::string* error) {
    if (!check_thread(error)) return false;
    const auto keep_alive = shared_from_this();
    CudaAllocation* retired = nullptr;
    {
        std::lock_guard<std::mutex> lock(impl_->retired_mutex);
        retired = impl_->retired;
        impl_->retired = nullptr;
    }
    if (!retired) return true;
    CurrentContext current(*impl_->driver, impl_->context, error);
    bool drained = current && cuda_ok(*impl_->driver, impl_->driver->cuCtxSynchronize(), "cuCtxSynchronize", error);
    while (drained && retired) {
        if (retired->registered_ && !cuda_ok(*impl_->driver, impl_->driver->cuMemHostUnregister(retired->info_.host_base),
                     "cuMemHostUnregister", error)) {
            drained = false;
            break;
        }
        auto* next = retired->retired_next_;
        auto found = impl_->allocations.find(retired->info_.device_base);
        if (found != impl_->allocations.end() && found->second.generation == retired->info_.generation &&
            found->second.owner.expired())
            impl_->allocations.erase(found);
        if (!retired->info_.segment) std::free(retired->info_.host_base);
        {
            std::lock_guard<std::mutex> lock(impl_->retired_mutex);
            impl_->retired_bytes -= retired->info_.allocation_bytes;
        }
        delete retired;
        retired = next;
    }
    if (retired) {
        std::lock_guard<std::mutex> lock(impl_->retired_mutex);
        auto* last = retired;
        while (last->retired_next_) last = last->retired_next_;
        last->retired_next_ = impl_->retired;
        impl_->retired = retired;
    }
    return drained;
}

bool CudaStorage::close(std::string* error) {
    if (impl_->closed) return true;
    if (!check_thread(error) || !collect(error)) return false;
    // A final deleter can run between the weak reference expiry and its queue insertion.
    // Registry entries leave only after collection frees their pages.
    if (!impl_->allocations.empty()) return fail(error, "CUDA storage still has allocation owners or pending releases.");
    if (!cuda_ok(*impl_->driver, impl_->driver->cuDevicePrimaryCtxRelease(impl_->device),
                 "cuDevicePrimaryCtxRelease", error)) return false;
    impl_->context = nullptr;
    impl_->closed = true;
    return true;
}

uint64_t CudaStorage::pending_bytes() const {
    std::lock_guard<std::mutex> lock(impl_->retired_mutex);
    return impl_->retired_bytes;
}

size_t CudaStorage::live_allocations() const {
    size_t count = 0;
    for (const auto& allocation : impl_->allocations)
        if (!allocation.second.owner.expired()) ++count;
    return count;
}

bool CudaStorage::check_copy(const std::shared_ptr<Allocation>& allocation, uint64_t offset,
                            uint64_t bytes, std::string* error) const {
    if (!check_thread(error)) return false;
    const auto found = allocation ? impl_->allocations.find(allocation->info().device_base)
                                  : impl_->allocations.end();
    if (found == impl_->allocations.end() || found->second.owner.lock() != allocation ||
        offset > found->second.bytes || bytes > found->second.bytes - offset)
        return fail(error, "The CUDA copy range is outside this owner's allocation.");
    return true;
}

bool CudaStorage::copy_from_host(const std::shared_ptr<Allocation>& allocation, uint64_t offset,
                                const void* source, uint64_t bytes, std::string* error) {
    if (!check_copy(allocation, offset, bytes, error)) return false;
    if (!source && bytes) return fail(error, "The CUDA copy source is null.");
    if (!bytes) return true;
    CurrentContext current(*impl_->driver, impl_->context, error);
    return current && cuda_ok(*impl_->driver,
        impl_->driver->cuMemcpyHtoD(cu::CUdeviceptr(allocation->info().device_base + offset), source, size_t(bytes)),
        "cuMemcpyHtoD", error);
}

bool CudaStorage::copy_to_host(const std::shared_ptr<Allocation>& allocation, uint64_t offset,
                              void* destination, uint64_t bytes, std::string* error) {
    if (!check_copy(allocation, offset, bytes, error)) return false;
    if (!destination && bytes) return fail(error, "The CUDA copy destination is null.");
    if (!bytes) return true;
    CurrentContext current(*impl_->driver, impl_->context, error);
    return current && cuda_ok(*impl_->driver,
        impl_->driver->cuMemcpyDtoH(destination, cu::CUdeviceptr(allocation->info().device_base + offset), size_t(bytes)),
        "cuMemcpyDtoH", error);
}

}  // namespace caliper_producer_linux

// CUDA storage and stream completion. The reader thread owns its current
// context. A failed drain must retain the claim because work can still read it.
#include "compute/device/device_adapter.h"
#include "compute/device/cuda/cuda_driver.h"
#include "compute/device/cuda/cuda_storage.h"

#include <cstring>
#include <cstdio>
#include <utility>

namespace caliper::device {
#ifdef _WIN32
std::unique_ptr<Interop> pair_device(const uint8_t* uuid);
#endif
namespace {
namespace cu = caliper_host::cudadrv;

struct Primary {
    cu::CUdevice device{};
    cu::CUcontext context{};
    bool pushed = false;

    ~Primary() {
        if (!context) return;
        const auto& driver = cu::host_api();
        cu::CUcontext current = nullptr;
        if (pushed && (driver.cuCtxGetCurrent(&current) || current != context ||
                       driver.cuCtxPopCurrent(&current)))
            std::fprintf(stderr, "Could not restore the previous CUDA context.\n");
        if (driver.cuDevicePrimaryCtxRelease(device))
            std::fprintf(stderr, "Could not release the CUDA primary context.\n");
    }
};

class PendingRead final : public Read {
public:
    const cu::HostApi& driver = cu::host_api();
    void* context = nullptr;
    void* stream = nullptr;
    void* event = nullptr;
    // The holder can outlive the process's last safe opportunity to synchronize.
    std::unique_ptr<std::shared_ptr<void>> owner;
    std::function<bool()> admitted;
    bool recorded = false;
    ReadStatus status = ReadStatus::Pending;

    bool current() const {
        void* active = nullptr;
        return (!admitted || admitted()) && !driver.cuCtxGetCurrent(&active) && active == context;
    }

    ReadStatus poll() override {
        if (status != ReadStatus::Pending) return status;
        if (!current()) return ReadStatus::Failed;
        constexpr int not_ready = 600;  // CUDA_ERROR_NOT_READY in cuda.h
        int result = driver.cuEventQuery(event);
        if (result != not_ready) status = result ? ReadStatus::Failed : ReadStatus::Complete;
        return status;
    }

    bool wait() override {
        if (status == ReadStatus::Pending && recorded && current())
            status = driver.cuEventSynchronize(event) ? ReadStatus::Failed : ReadStatus::Complete;
        return status == ReadStatus::Complete;
    }

    ~PendingRead() override {
        if (!event) return;
        // A callback can fail after it submitted work. Without proof of
        // completion, releasing the mapping would let a writer reuse live pages.
        if (!wait() && (!current() || driver.cuStreamSynchronize(stream))) {
            owner.release();
            return;
        }
        driver.cuEventDestroy(event);
    }
};

class Cuda final : public DeviceAdapter {
public:
    CaliperDeviceKind kind() const override { return CALIPER_DEV_CUDA; }

#ifdef _WIN32
    // Only the Windows backend exports native image handles.
    std::unique_ptr<Interop> pair(const uint8_t* uuid) override { return pair_device(uuid); }
#endif
    std::vector<Info> probe() const override {
        const auto& driver = cu::host_api();
        int count = 0;
        if (!driver.ok || driver.cuDeviceGetCount(&count)) return {};
        std::vector<Info> devices;
        for (int ordinal = 0; ordinal < count; ++ordinal) {
            auto p = cu::query_device(ordinal);
            if (!p.found) continue;
            // Free memory requires a current context. device.v1 accepts a capacity hint.
            devices.push_back({ordinal, p.name[0] ? p.name : "CUDA", p.total_bytes,
                               p.total_bytes, p.shared_physical_memory});
        }
        return devices;
    }

    Capabilities capabilities(int index) const override {
        const auto p = cu::query_device(index);
        // Direct process mappings require both pageable access and host page tables.
        Capabilities caps{p.ats_access, p.found, p.found};
        caps.registered_storage = p.ats_access && p.shared_physical_memory;
        return caps;
    }

    std::shared_ptr<Storage> open_storage(int index, std::string& error) override {
        return caliper_producer_linux::CudaStorage::create(index, &error);
    }

    std::unique_ptr<Context> activate(int index, std::string& error) override {
        const auto& driver = cu::host_api();
        auto primary = std::make_shared<Primary>();
        cu::CUuuid uuid{};
        if (!driver.ok || driver.cuDeviceGet(&primary->device, index) ||
            driver.cuDeviceGetUuid(&uuid, primary->device) ||
            driver.cuDevicePrimaryCtxRetain(&primary->context, primary->device) ||
            driver.cuCtxPushCurrent(primary->context)) {
            error = "CUDA could not activate the primary context.";
            return {};
        }
        primary->pushed = true;
        auto ctx = std::make_unique<Context>();
        ctx->index = index;
        ctx->owner = std::move(primary);
        static_assert(sizeof(uuid.bytes) == sizeof(ctx->uuid));
        std::memcpy(ctx->uuid.data(), uuid.bytes, sizeof(uuid.bytes));
        return ctx;
    }

    std::shared_ptr<void> create_stream(std::string& error) override {
        const auto& driver = cu::host_api();
        void* stream = nullptr;
        // CU_STREAM_NON_BLOCKING keeps viewer events independent of the default stream.
        if (!driver.cuStreamCreate || !driver.cuStreamDestroy || driver.cuStreamCreate(&stream, 1)) {
            error = "CUDA could not create the viewer stream.";
            return {};
        }
        return {stream, driver.cuStreamDestroy};
    }

    std::unique_ptr<Segment> allocate(uint64_t bytes, void* device, std::string& error) override {
        // Anonymous slots, like named slots, are CPU-visible pages on an ATS device.
        if (!shared(0, error)) return {};
        return host().allocate(bytes, device, error);
    }

    std::unique_ptr<Segment> create_segment(const SegmentSpec& spec, std::string& error) override {
        if (!shared(spec.index, error)) return {};
        return host().create_segment({spec.name, spec.bytes, 0, spec.file}, error);
    }

    std::unique_ptr<Segment> open_segment(const SegmentSpec& spec, std::string& error) override {
        if (!shared(spec.index, error)) return {};
        return host().open_segment({spec.name, spec.bytes, 0, spec.file}, error);
    }

    std::unique_ptr<Segment> import_memory(const ExternalMemory& memory, int index,
                                          std::string& error, void* device) override {
        if (!shared(index, error)) return {};
        return host().import_memory(memory, 0, error, device);
    }

    std::unique_ptr<Segment> wrap_tensor(const TensorMemory& tensor, std::string& error) override {
        if (tensor.dlpack != dlpack_type(kind()) || !tensor.data || !tensor.bytes ||
            !capabilities(tensor.index).wraps_in_place) {
            error = "Invalid CUDA tensor device or byte range.";
            return {};
        }
        if (tensor.host_base) {
            // Only a known process mapping supplies a CPU alias. A device
            // pointer with the same numeric value does not prove host access.
            if (!shared(tensor.index, error) || tensor.data != tensor.host_base ||
                !tensor.owner || tensor.byte_offset > tensor.host_bytes ||
                tensor.bytes > tensor.host_bytes - tensor.byte_offset) {
                error = "Invalid CUDA mapping extent.";
                return {};
            }
            auto view = tensor;
            view.index = 0;
            view.dlpack = dlpack_type(CALIPER_DEV_CPU);
            return host().wrap_tensor(view, error);
        }
        const auto& driver = cu::host_api();
        const auto address = reinterpret_cast<uintptr_t>(tensor.data);
        cu::CUdeviceptr base = 0;
        size_t bytes = 0;
        int ordinal = -1;
        // A device pointer is valid only in its owning context and allocation.
        if (!driver.ok || !driver.cuCtxGetDevice || driver.cuCtxGetDevice(&ordinal) ||
            ordinal != tensor.index || driver.cuMemGetAddressRange(&base, &bytes, address) ||
            address < base || address - base > bytes ||
            tensor.byte_offset > bytes - (address - base) ||
            tensor.bytes > bytes - (address - base) - tensor.byte_offset) {
            error = "The tensor exceeds its CUDA allocation or belongs to another device.";
            return {};
        }
        auto view = std::make_unique<Segment>();
        view->memory.kind = ExternalKind::DevicePointer;
        view->memory.handle = reinterpret_cast<void*>(base);
        view->memory.size = bytes;
        view->memory.owner = tensor.owner;
        view->memory.read_only = true;
        view->data = tensor.data;
        view->bytes = tensor.bytes;
        view->offset = address - base + tensor.byte_offset;
        return view;
    }

    std::unique_ptr<Read> read(const Segment& segment, const ReadSpec& spec, std::string& error) override {
        if (!spec.stream) return host().read(segment, spec, error);
        auto read = std::make_unique<PendingRead>();
        const auto& d = read->driver;
        int capture = 0;
        int ordinal = -1;
        read->stream = spec.stream;
        read->admitted = spec.admitted;
        // Recording an event during graph capture does not prove completion of a live read.
        if (!d.ok || !d.cuStreamGetCtx || !d.cuStreamIsCapturing || !d.cuCtxGetDevice ||
            !d.cuEventCreate || !d.cuEventRecord || !d.cuEventQuery || !d.cuEventSynchronize ||
            !d.cuEventDestroy || !d.cuStreamSynchronize || !spec.submit || !segment.memory.owner ||
            spec.ready.kind != ExternalSync::Drained ||
            d.cuStreamGetCtx(spec.stream, &read->context) || !read->context || !read->current() ||
            d.cuStreamIsCapturing(spec.stream, &capture) || capture ||
            d.cuCtxGetDevice(&ordinal) || !shared(ordinal, error)) {
            error = "The CUDA stream, context or device cannot read shared slots.";
            return {};
        }
        read->owner = std::make_unique<std::shared_ptr<void>>(segment.memory.owner);
        if (d.cuEventCreate(&read->event, 0)) {  // default event flags permit host completion queries
            error = "CUDA could not create a completion event.";
            return {};
        }
        auto input = segment;
        input.index = ordinal;
        input.context = read->context;
        if (!spec.submit(input, spec.stream) || !read->current() || d.cuEventRecord(read->event, spec.stream)) {
            error = "CUDA could not submit or record the live slot read.";
            return {};
        }
        read->recorded = true;
        return read;
    }

    bool copy_to_host(const Segment& s, void* dst, std::string& error) override {
        if (s.host_pointer) return host().copy_to_host(s, dst, error);
        const auto& d = cu::host_api();
        if (d.ok && dst && !d.cuMemcpyDtoH(dst, uintptr_t(s.memory.handle) + s.offset, s.bytes)) return true;
        error = "CUDA could not copy the tensor to CPU memory.";
        return false;
    }
    bool copy_from_host(const void* src, Segment& s, std::string& error) override {
        if (s.host_pointer) return host().copy_from_host(src, s, error);
        const auto& d = cu::host_api();
        if (d.ok && src && !s.memory.read_only &&
            !d.cuMemcpyHtoD(uintptr_t(s.memory.handle) + s.offset, src, s.bytes)) return true;
        error = "CUDA could not write the destination tensor.";
        return false;
    }

private:
    static DeviceAdapter& host() { return *find(CALIPER_DEV_CPU); }
    bool shared(int index, std::string& error) const {
        if (capabilities(index).shared_segments) return true;
        error = "This device cannot access shared host pages.";
        return false;
    }
};
}  // namespace

DeviceAdapter& register_cuda() {
    static Cuda adapter;
    return adapter;
}
}  // namespace caliper::device

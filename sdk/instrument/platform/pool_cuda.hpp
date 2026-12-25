#pragma once
#define CALIPER_EXPORTABLE_POOL_CUDA 1
#include <torch/csrc/cuda/CUDAPluggableAllocator.h>
#include <c10/cuda/CUDACachingAllocator.h>
#if CALIPER_EXPORTABLE_POOL_ATEN
#include <ATen/cuda/MemPool.h>
#include <c10/cuda/CUDAGuard.h>
#endif

#include <map>
#include <memory>
#include <mutex>
#include <optional>

#include <caliper/adapters/detail/handles.hpp>
namespace caliper::adapters {
// ===========================================================================
// §1  Self-contained CUDA driver VMM mini-loader
// ===========================================================================
// Structs/enums mirror the stable driver ABI in cuda.h (VMM APIs, CUDA 10.2+),
// same reserved-padding style as src/host/cuda_driver.h but self-contained: the
// SDK must not include host-internal headers. Only the layouts the pool uses.
// (Includes for this section are hoisted above the namespace — see top.)

namespace detail {

using CUresult                     = int;                 // CUDA_SUCCESS == 0
using CUdeviceptr                  = unsigned long long;  // cuda.h
using CUmemGenericAllocationHandle = unsigned long long;  // cuda.h
using CUcontext                    = struct CUctx_st*;    // cuda.h
using CUdevice                     = int;                 // cuda.h
constexpr CUresult kCudaSuccess = 0;

// CUmemAllocationType (cuda.h).
enum CUmemAllocationType : unsigned int {
    CU_MEM_ALLOCATION_TYPE_INVALID = 0x0,
    CU_MEM_ALLOCATION_TYPE_PINNED  = 0x1,
};
// CUmemAllocationHandleType (cuda.h): POSIX fd == 1, opaque Win32 == 2.
enum CUmemAllocationHandleType : unsigned int {
    CU_MEM_HANDLE_TYPE_NONE                  = 0x0,
    CU_MEM_HANDLE_TYPE_POSIX_FILE_DESCRIPTOR = 0x1,
    CU_MEM_HANDLE_TYPE_WIN32                 = 0x2,
};
// CUmemLocationType (cuda.h).
enum CUmemLocationType : unsigned int {
    CU_MEM_LOCATION_TYPE_INVALID = 0x0,
    CU_MEM_LOCATION_TYPE_DEVICE  = 0x1,
};
// CUmemAllocationGranularity_flags (cuda.h).
enum CUmemAllocationGranularity_flags : unsigned int {
    CU_MEM_ALLOC_GRANULARITY_MINIMUM     = 0x0,
    CU_MEM_ALLOC_GRANULARITY_RECOMMENDED = 0x1,
};
// CUmemAccess_flags (cuda.h): READWRITE == 0x3.
enum CUmemAccess_flags : unsigned int {
    CU_MEM_ACCESS_FLAGS_PROT_NONE      = 0x0,
    CU_MEM_ACCESS_FLAGS_PROT_READ      = 0x1,
    CU_MEM_ACCESS_FLAGS_PROT_READWRITE = 0x3,
};

// CUmemLocation (cuda.h).
struct CUmemLocation {
    CUmemLocationType type;
    int               id;
};
// CUmemAllocationProp (cuda.h, v1 layout). The trailing allocFlags block keeps
// the reserved bytes so the driver reads the whole struct.
struct CUmemAllocationProp {
    CUmemAllocationType       type;
    CUmemAllocationHandleType requestedHandleTypes;
    CUmemLocation             location;
    void*                     win32HandleMetaData;
    struct {
        unsigned char  compressionType;
        unsigned char  gpuDirectRDMACapable;
        unsigned short usage;
        unsigned char  reserved[4];
    } allocFlags;
};
// CUmemAccessDesc (cuda.h).
struct CUmemAccessDesc {
    CUmemLocation     location;
    CUmemAccess_flags flags;
};

// The driver functions that the pool calls. The pool needs no link to the CUDA toolkit.
struct CuVmmApi {
    CUresult (*cuMemGetAllocationGranularity)(size_t*, const CUmemAllocationProp*,
                                              CUmemAllocationGranularity_flags);
    CUresult (*cuMemCreate)(CUmemGenericAllocationHandle*, size_t,
                            const CUmemAllocationProp*, unsigned long long);
    CUresult (*cuMemAddressReserve)(CUdeviceptr*, size_t, size_t, CUdeviceptr,
                                    unsigned long long);
    CUresult (*cuMemMap)(CUdeviceptr, size_t, size_t,
                         CUmemGenericAllocationHandle, unsigned long long);
    CUresult (*cuMemSetAccess)(CUdeviceptr, size_t, const CUmemAccessDesc*, size_t);
    CUresult (*cuMemExportToShareableHandle)(void*, CUmemGenericAllocationHandle,
                                             CUmemAllocationHandleType,
                                             unsigned long long);
    CUresult (*cuMemUnmap)(CUdeviceptr, size_t);
    CUresult (*cuMemRelease)(CUmemGenericAllocationHandle);
    CUresult (*cuMemAddressFree)(CUdeviceptr, size_t);
    CUresult (*cuDeviceGet)(CUdevice*, int);
    CUresult (*cuDevicePrimaryCtxRetain)(CUcontext*, CUdevice);
    CUresult (*cuDevicePrimaryCtxRelease)(CUdevice);
    CUresult (*cuCtxPushCurrent)(CUcontext);
    CUresult (*cuCtxPopCurrent)(CUcontext*);
    CUresult (*cuStreamSynchronize)(cudaStream_t);
    CUresult (*cuCtxSynchronize)();
};

}  // namespace detail
#include <caliper/adapters/detail/export.hpp>
namespace detail {

// Resolves the table once for the process. Any missing symbol → nullptr, which
// the pool reports as ok() == false so callers fall back — never a null call.
inline const CuVmmApi* load_cu_vmm() {
    static const CuVmmApi* cached = [] () -> const CuVmmApi* {
        void* lib = cu_lib_open();
        if (!lib) return nullptr;
        static CuVmmApi a{};
        struct Entry { void** slot; const char* name; };
        const Entry entries[] = {
            {reinterpret_cast<void**>(&a.cuMemGetAllocationGranularity),
                 "cuMemGetAllocationGranularity"},
            {reinterpret_cast<void**>(&a.cuMemCreate),                  "cuMemCreate"},
            {reinterpret_cast<void**>(&a.cuMemAddressReserve),          "cuMemAddressReserve"},
            {reinterpret_cast<void**>(&a.cuMemMap),                     "cuMemMap"},
            {reinterpret_cast<void**>(&a.cuMemSetAccess),               "cuMemSetAccess"},
            {reinterpret_cast<void**>(&a.cuMemExportToShareableHandle), "cuMemExportToShareableHandle"},
            {reinterpret_cast<void**>(&a.cuMemUnmap),                   "cuMemUnmap"},
            {reinterpret_cast<void**>(&a.cuMemRelease),                 "cuMemRelease"},
            {reinterpret_cast<void**>(&a.cuMemAddressFree),             "cuMemAddressFree"},
            {reinterpret_cast<void**>(&a.cuDeviceGet),                  "cuDeviceGet"},
            {reinterpret_cast<void**>(&a.cuDevicePrimaryCtxRetain),     "cuDevicePrimaryCtxRetain"},
            {reinterpret_cast<void**>(&a.cuDevicePrimaryCtxRelease),    "cuDevicePrimaryCtxRelease_v2"},
            {reinterpret_cast<void**>(&a.cuCtxPushCurrent),             "cuCtxPushCurrent_v2"},
            {reinterpret_cast<void**>(&a.cuCtxPopCurrent),              "cuCtxPopCurrent_v2"},
            {reinterpret_cast<void**>(&a.cuStreamSynchronize),          "cuStreamSynchronize"},
            {reinterpret_cast<void**>(&a.cuCtxSynchronize),             "cuCtxSynchronize"},
        };
        for (const Entry& e : entries) {
            *e.slot = cu_lib_sym(lib, e.name);
            if (*e.slot == nullptr) return nullptr;   // hole → whole load fails
        }
        return &a;
    }();
    return cached;
}

}  // namespace detail

// ===========================================================================
// §2  ExportablePool — shareable-handle MemPool
// ===========================================================================
class ExportablePool {
public:
    // RAII: tensors allocated while a Scope is alive land in the pool. Returned
    // by value from use() (guaranteed elision, C++17); non-copyable/movable so
    // the begin/end pool pair is balanced exactly once.
    class Scope {
    public:
        Scope(const Scope&)            = delete;
        Scope& operator=(const Scope&) = delete;
        Scope(Scope&&)                 = delete;
        Scope& operator=(Scope&&)      = delete;
        ~Scope() {
            if (owner_) {
                const auto device = static_cast<c10::DeviceIndex>(owner_->device_);
                const auto id = owner_->pool_->id();
                c10::cuda::CUDACachingAllocator::endAllocateToPool(device, id);
#if CALIPER_EXPORTABLE_POOL_ATEN
                c10::cuda::CUDACachingAllocator::releasePool(device, id);
#endif
            }
        }
    private:
        friend class ExportablePool;
        explicit Scope(ExportablePool* owner) {
            if (!owner || !owner->ok_) return;
#if !CALIPER_EXPORTABLE_POOL_ATEN
            ctx_ = std::make_unique<c10::cuda::MemPoolContext>(owner->pool_.get());
#endif
            c10::cuda::CUDACachingAllocator::beginAllocateToPool(
                static_cast<c10::DeviceIndex>(owner->device_), owner->pool_->id(),
                [](cudaStream_t) { return true; });   // route every stream
            owner_ = owner;
        }
        ExportablePool* owner_ = nullptr;
#if !CALIPER_EXPORTABLE_POOL_ATEN
        std::unique_ptr<c10::cuda::MemPoolContext> ctx_;
#endif
    };

    explicit ExportablePool(int device_index) : device_(device_index) {
        if (!blocks_->cu) return;             // no driver / missing symbol
        // Hardware finding (cold start): torch's CUDA caching allocator
        // initializes lazily on the first CUDA op; beginAllocateToPool on the
        // uninitialized per-device table terminates the process when the pool
        // scope is the process's FIRST CUDA use. Force init here.
        if (!torch::cuda::is_available()) return;   // ok_ stays false -> fallback
#if CALIPER_EXPORTABLE_POOL_ATEN
        at::globalContext().lazyInitDevice(at::kCUDA);
#else
        at::globalContext().lazyInitCUDA();
#endif
        allocator_ = torch::cuda::CUDAPluggableAllocator::createCustomAllocator(
            [blocks = blocks_](size_t size, int device, cudaStream_t) {
                return blocks->alloc(size, device);
            },
            [blocks = blocks_](void* ptr, size_t, int device, cudaStream_t stream) {
                blocks->free(ptr, device, stream);
            });
        if (!allocator_) return;
#if CALIPER_EXPORTABLE_POOL_ATEN
        const c10::cuda::CUDAGuard guard(static_cast<c10::DeviceIndex>(device_));
        pool_ = std::make_unique<at::cuda::MemPool>(allocator_);
#else
        pool_ = std::make_unique<c10::cuda::MemPool>(allocator_.get(),
                                                     /*is_user_created=*/true);
#endif
        ok_ = true;
    }

    // Releases the imports of the bridge. A tensor can live longer than the pool: its block stays mapped until
    // Torch releases it. Before PyTorch 2.11, Torch does not own the callbacks of a pool, thus there the
    // destructor waits for the device and releases all blocks.
    ~ExportablePool() {
#if CALIPER_EXPORTABLE_POOL_ATEN
        // Torch can call Blocks::free() when its pool releases cached memory.
        pool_.reset();
#else
        if (ok_ && pool_) {
            // Drop torch's bookkeeping for this private pool.
            c10::cuda::CUDACachingAllocator::releasePool(
                static_cast<c10::DeviceIndex>(device_), pool_->id());
        }
#endif
        std::lock_guard<std::mutex> lock(blocks_->mu);
        // The destructor is a frame-thread call site, so bridge releases are
        // legal here: drain whatever the allocator callbacks queued, then
        // release the import of every block torch still holds.
        if (import_bridge_) {
            for (CaliperAllocId id : blocks_->pending_releases)
                import_bridge_->release_allocation(id);
            for (const auto& [base, id] : blocks_->imports)
                if (id != 0) import_bridge_->release_allocation(id);
        }
        blocks_->pending_releases.clear();
        blocks_->imports.clear();
#if !CALIPER_EXPORTABLE_POOL_ATEN
        if (!blocks_->live.empty() && blocks_->wait(device_, std::nullopt)) {
            for (const auto& [base, block] : blocks_->live) blocks_->reclaim(block);
            blocks_->live.clear();
        }
#endif
    }

    ExportablePool(const ExportablePool&)            = delete;
    ExportablePool& operator=(const ExportablePool&) = delete;

    bool                 ok() const       { return ok_; }
    const AllocRegistry& registry() const { return blocks_->registry; }
    Scope                use()            { return Scope(this); }

    // §3 to_bridge — see below the class.
    std::optional<BridgeRef> to_bridge(caliper::Bridge& bridge, const at::Tensor& t);

private:

    struct Block {
        detail::CUdeviceptr                  va;
        size_t                               size;   // granularity-padded
        detail::CUmemGenericAllocationHandle mem;
        void*                                os_handle;
    };

    // The blocks of the pool. The pool and its Torch callbacks share them. Torch keeps the callbacks while a
    // tensor uses a block, thus this state ends with the last release. Its end makes no driver call: at the
    // end of the process, CUDA can already be shut down, and the driver returns the memory of the process.
    struct Blocks {
        const detail::CuVmmApi* cu = detail::load_cu_vmm();
        AllocRegistry registry;
        std::mutex mu;      // guards the members below
        std::map<uintptr_t, Block> live;
        std::map<uintptr_t, CaliperAllocId> imports;     // base -> id (0 = negative)
        std::vector<CaliperAllocId> pending_releases;    // freed off-thread

        // Waits for the operations of the stream, or of the device if the stream is not known. cuMemUnmap does
        // not wait. Torch frees a block on any thread, and a thread that never used CUDA has no context. Thus
        // the wait makes the primary context current, which is the context of Torch. A false result means that
        // the device reported an error.
        bool wait(int ordinal, std::optional<cudaStream_t> stream) const {
            detail::CUdevice device{};
            detail::CUcontext context{};
            if (cu->cuDeviceGet(&device, ordinal) != detail::kCudaSuccess ||
                cu->cuDevicePrimaryCtxRetain(&context, device) != detail::kCudaSuccess)
                return false;
            bool done = false;
            if (cu->cuCtxPushCurrent(context) == detail::kCudaSuccess) {
                done = (stream ? cu->cuStreamSynchronize(*stream) : cu->cuCtxSynchronize()) ==
                       detail::kCudaSuccess;
                cu->cuCtxPopCurrent(&context);
            }
            cu->cuDevicePrimaryCtxRelease(device);
            return done;
        }

        // Full teardown of one block (caller holds mu): unmap, release, free VA,
        // close the shareable handle. Order mirrors the driver's ownership graph.
        void reclaim(const Block& b) {
            cu->cuMemUnmap(b.va, b.size);
            cu->cuMemRelease(b.mem);
            cu->cuMemAddressFree(b.va, b.size);
            detail::close_os_handle(b.os_handle);
        }

        // Pluggable-allocator alloc fn: cuMemCreate a shareable block, map it, grant
        // device RW, export the handle, register (base -> {size, handle}). Any
        // driver failure unwinds and returns nullptr (torch treats it as OOM).
        void* alloc(size_t size, int device) {
            detail::CUmemAllocationProp prop{};
            prop.type                 = detail::CU_MEM_ALLOCATION_TYPE_PINNED;
            prop.requestedHandleTypes = detail::kHandleType;
            prop.location.type        = detail::CU_MEM_LOCATION_TYPE_DEVICE;
            prop.location.id          = device;
            detail::configure_export(prop);
            size_t gran = 0;
            if (cu->cuMemGetAllocationGranularity(
                    &gran, &prop, detail::CU_MEM_ALLOC_GRANULARITY_MINIMUM)
                    != detail::kCudaSuccess || gran == 0)
                return nullptr;
            const size_t padded = ((size + gran - 1) / gran) * gran;

            detail::CUmemGenericAllocationHandle mem{};
            if (cu->cuMemCreate(&mem, padded, &prop, 0) != detail::kCudaSuccess)
                return nullptr;

            detail::CUdeviceptr va = 0;
            if (cu->cuMemAddressReserve(&va, padded, 0, 0, 0) != detail::kCudaSuccess) {
                cu->cuMemRelease(mem);
                return nullptr;
            }
            if (cu->cuMemMap(va, padded, 0, mem, 0) != detail::kCudaSuccess) {
                cu->cuMemAddressFree(va, padded);
                cu->cuMemRelease(mem);
                return nullptr;
            }
            detail::CUmemAccessDesc acc{};
            acc.location.type = detail::CU_MEM_LOCATION_TYPE_DEVICE;
            acc.location.id   = device;
            acc.flags         = detail::CU_MEM_ACCESS_FLAGS_PROT_READWRITE;
            if (cu->cuMemSetAccess(va, padded, &acc, 1) != detail::kCudaSuccess) {
                cu->cuMemUnmap(va, padded);
                cu->cuMemAddressFree(va, padded);
                cu->cuMemRelease(mem);
                return nullptr;
            }

            void* os_handle = nullptr;
            if (!detail::export_handle(*cu, mem, os_handle)) {
                cu->cuMemUnmap(va, padded);
                cu->cuMemAddressFree(va, padded);
                cu->cuMemRelease(mem);
                return nullptr;
            }

            void* ptr = reinterpret_cast<void*>(va);
            const uintptr_t base = reinterpret_cast<uintptr_t>(ptr);
            {
                std::lock_guard<std::mutex> lock(mu);
                live[base] = Block{va, padded, mem, os_handle};
            }
            registry.add(base, padded, os_handle);
            return ptr;
        }

        // Pluggable-allocator free fn: reverse of alloc. Waits for the stream of the
        // block, deregisters from the AllocRegistry, QUEUES the host-import release,
        // then reclaims the driver resources and closes the shareable handle. Torch waited
        // for the other streams that the program recorded for the block. After a failed
        // wait the block stays mapped, because an operation can still use it.
        // Queued, not called: torch may invoke this callback from any thread, and the
        // Bridge is frame-thread-only by contract — the queue drains in
        // to_bridge()/~ExportablePool, both instrument frame-thread call sites.
        void free(void* ptr, int device, cudaStream_t stream) {
            if (!wait(device, stream)) return;
            const uintptr_t base = reinterpret_cast<uintptr_t>(ptr);
            std::lock_guard<std::mutex> lock(mu);
            auto it = live.find(base);
            if (it == live.end()) return;             // not one of ours
            const Block b = it->second;
            live.erase(it);
            registry.remove(base);
            if (auto ci = imports.find(base); ci != imports.end()) {
                if (ci->second != 0)
                    pending_releases.push_back(ci->second);
                imports.erase(ci);                    // clear the per-base cache
            }
            reclaim(b);
        }
    };

    const std::shared_ptr<Blocks> blocks_ = std::make_shared<Blocks>();
    int                           device_ = 0;
    bool                          ok_     = false;

    std::shared_ptr<c10::cuda::CUDACachingAllocator::CUDAAllocator> allocator_;
#if CALIPER_EXPORTABLE_POOL_ATEN
    std::unique_ptr<at::cuda::MemPool> pool_;
#else
    std::unique_ptr<c10::cuda::MemPool>                             pool_;
#endif

    caliper::Bridge* import_bridge_ = nullptr;
};

// ===========================================================================
// §3  to_bridge glue
// ===========================================================================
inline std::optional<BridgeRef>
ExportablePool::to_bridge(caliper::Bridge& bridge, const at::Tensor& t) {
    if (!ok_) return std::nullopt;
    const uint64_t extent =
        static_cast<uint64_t>(t.numel()) * static_cast<uint64_t>(t.element_size());
    auto hit = blocks_->registry.find(t.data_ptr(), extent);
    if (!hit) return std::nullopt;               // tensor is not pool-backed

    std::lock_guard<std::mutex> lock(blocks_->mu);
    import_bridge_ = &bridge;                     // remembered for the drains
    // Frame-thread call site: drain releases queued by off-thread frees.
    for (CaliperAllocId id : blocks_->pending_releases) bridge.release_allocation(id);
    blocks_->pending_releases.clear();
    // Re-validate under the lock: a Blocks::free between registry.find and here
    // means the handle is gone — and a FUTURE block may reuse this base, so
    // caching a negative for it would silently disable zero-copy forever.
    if (blocks_->live.find(hit->base) == blocks_->live.end()) return std::nullopt;
    auto it = blocks_->imports.find(hit->base);
    if (it == blocks_->imports.end()) {
        // Import once per block. 0 = host declined; cache it as a permanent
        // negative for this block so we never re-ask (caller stays on fallback).
        const CaliperAllocId id =
            bridge.import_allocation(hit->os_handle, hit->size, detail::kBridgeHandleType);
        it = blocks_->imports.emplace(hit->base, id).first;
    }
    if (it->second == 0) return std::nullopt;     // negative-cached
    return BridgeRef{it->second, hit->offset};
}

}  // namespace caliper::adapters

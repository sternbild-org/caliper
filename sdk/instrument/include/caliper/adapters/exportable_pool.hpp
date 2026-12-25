#pragma once
/* caliper/adapters/exportable_pool.hpp — a torch MemPool whose blocks are
 * cuMemCreate'd with a shareable handle type, so the bridge can IMPORT them
 * (tensor_bridge.v1_2) and update textures with zero copies of the data.
 * Instrument-side only: the host links no ML framework. Every failure degrades to "not pool-backed": the
 * caller falls back to the v1/v1.1 path (stream_to_tensor + update_texture).
 *
 * The CUDA implementation has three sections:
 *   §1  Self-contained CUDA-driver VMM mini-loader (nvcuda.dll / libcuda.so.1).
 *       Resolves ONLY the driver symbols the pool needs — no toolkit link,
 *       no host-internal headers (those of src/host), no cuInit (torch owns the ctx).
 *   §2  ExportablePool — a CUDAPluggableAllocator whose alloc fn cuMemCreate's
 *       shareable blocks + registers them; a Torch MemPool over it; a
 *       Scope RAII that routes in-scope tensor allocations into the pool.
 *   §3  to_bridge() glue — resolves a tensor's device ptr in the AllocRegistry,
 *       imports its block into the bridge once (cached by base; negative-cached
 *       on import failure), returns BridgeRef{alloc, offset}.
 *
 * Torch 2.5.1 API surface this is written against (verified in the local
 * libtorch, file:line):
 *   - torch/csrc/cuda/CUDAPluggableAllocator.h:51  createCustomAllocator(
 *         std::function<void*(size_t,int,cudaStream_t)>,
 *         std::function<void(void*,size_t,int,cudaStream_t)>)
 *   - c10/cuda/CUDACachingAllocator.h:461  c10::cuda::MemPool(CUDAAllocator*,bool)
 *   - c10/cuda/CUDACachingAllocator.h:466  MemPool::id() -> MempoolId_t
 *   - c10/cuda/CUDACachingAllocator.h:479  MemPoolContext(MemPool*) RAII
 *   - c10/cuda/CUDACachingAllocator.h:372  beginAllocateToPool(DeviceIndex,
 *         MempoolId_t, std::function<bool(cudaStream_t)>)
 *   - c10/cuda/CUDACachingAllocator.h:379  endAllocateToPool(DeviceIndex,MempoolId_t)
 *   - c10/cuda/CUDACachingAllocator.h:417  releasePool(DeviceIndex,MempoolId_t)
 * PyTorch 2.11 and later use ATen/cuda/MemPool.h. That pool owns a reference
 * on its construction device. Each allocation scope holds a separate
 * reference, as in torch.cuda.use_mem_pool.
 */
#include <caliper/adapters/alloc_registry.hpp>
#include <caliper/caliper.hpp>
#include <torch/torch.h>

#include <cstdint>
#include <map>
#include <optional>

namespace caliper::adapters {

// A tensor located inside a pool block, expressed the way the v1.2 bridge wants
// it: an imported-allocation id plus the tensor's byte offset within it.
struct BridgeRef {
    CaliperAllocId alloc;
    uint64_t       offset;
};

// The MPS variant's storage view: the ObjC bridge pointer of the tensor
// storage's id<MTLBuffer>, the storage's full byte size, and the tensor's
// byte offset within it. Declared here so it
// compiles on every TU that includes this header.
struct MpsStorageRef {
    void*    buffer;
    uint64_t size;
    uint64_t offset;
};

}  // namespace caliper::adapters

// PyTorch 2.11 is the first version whose allocator owns the callbacks of a pool and calls the free function
// for each block (c10/cuda/CUDACachingAllocator.cpp, PrivatePool::allocator_ and release_block).
#if TORCH_VERSION_MAJOR > 2 || (TORCH_VERSION_MAJOR == 2 && TORCH_VERSION_MINOR >= 11)
#define CALIPER_EXPORTABLE_POOL_ATEN 1
#else
#define CALIPER_EXPORTABLE_POOL_ATEN 0
#endif
#include <caliper/adapters/detail/pool.hpp>

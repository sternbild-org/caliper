# Adapters

The adapter headers in Caliper SDK are instrument-side helpers. They are header-only, and Caliper App never includes them. They cover the torch adapter, the allocation registry, the exportable pool, the OBJ loader, and the orbit camera.

## `torch.hpp`

`caliper/adapters/torch.hpp` is a header-only bridge from a `torch::Tensor` to the frozen [`CaliperTensor`](tensor-and-arrow-headers.md#tensor-header). It compiles against the libtorch of the instrument, so torch stays out of Instrument ABI. Caliper App links no torch. The adapter hands the `CaliperTensor` to [`caliper.tensor_bridge.v1`](services/caliper-tensor-bridge-v1.md).

The adapter has three entry points:

<!-- BEGIN checked cpp_headers entry_points torch -->
| Entry Point | Use and Synchronization |
|---|---|
| `to_tensor(t)` | Use this call for CPU tensors or when you control the order. The adapter does no synchronization. |
| `synced_to_tensor(t)` | Use this call for device tensors on a v1 host. A full device barrier ensures that all device work ends before the handoff. |
| `stream_to_tensor(t, bridge_caps)` | For device tensors, pass `bridge.caps()`. The adapter uses a stream-ordered handoff when available and drains the device otherwise. |
<!-- END checked cpp_headers entry_points torch -->

### Copy Rejection

The adapter never silently copies. Each entry point returns `std::optional<CaliperTensor>`. On success, the value aliases the memory of the tensor with zero copies. When the tensor cannot be a v1 `CaliperTensor`, the entry point returns `std::nullopt` and copies nothing. The adapter rejects a tensor for these reasons:

- An unsupported dtype. Only `f32`, `f16`, `bf16`, `i64`, `i32` and `u8` map. It rejects `f64`, `bool`, complex, quantized and fp8.
- `ndim > 8`, because the frozen shape and strides arrays hold 8 entries.
- A non-contiguous layout, because the bridge assumes row-major order with no gaps.
- An MPS view with a nonzero storage offset (see below).
- A device other than CPU, MPS or CUDA.

The caller repairs the tensor in instrument code, for example with an explicit `.contiguous()` before the next call. Thus the cost of a copy is visible where the instrument pays it.

### MPS Offset and Contiguity

An MPS tensor must also have `storage_offset() == 0`. The frozen `CaliperTensor` has no storage-offset channel, and the bridge casts `storage().mutable_data()` straight to an `id<MTLBuffer>`. A view with a nonzero offset would start the buffer at the wrong address and silently address the wrong texels. The adapter rejects such a view. The caller then clones it with `.clone()`, or with `.contiguous()` of a materialized tensor, so the buffer starts at offset 0.

A per-kernel `select()` slice of an `(8,1,3,3)` weight has this problem. In the MNIST instrument the worker detaches the whole filter tensor and uses contiguous CPU data for the mosaic.

### Windows CUDA Tensors

A CUDA tensor maps to `CALIPER_DEV_CUDA`, with `data` set to the device pointer. The Vulkan renderer can use a CUDA kernel to write the image or transfer the data to a shared buffer (see [Zero-copy](../python/zero-copy-tensors.md)).

The adapter includes `caliper/adapters/detail/queue.hpp` for producer-stream lookup. At configure time, `sdk/instrument/adapters.cmake` copies `queue_cuda.hpp` on non-macOS builds with CUDA LibTorch, `queue_mac.hpp` on macOS, and `queue_cpu.hpp` otherwise to that header.

### Linux CUDA Tensors

On Linux, a CUDA tensor maps to `CALIPER_DEV_CUDA` with `data` set to the device pointer. With paired CUDA interop, `update_texture` uses only the direct CUDA kernel path (`direct-cmap` and `direct-blit`). `update_texture_from_alloc` draws from an imported allocation (`compute-imported` and `blit-imported`).

### `synced_to_tensor` Cost

`synced_to_tensor` is `to_tensor` preceded by a device drain. Thus the texture that Caliper App uploads this frame reflects every kernel that the instrument enqueued.

`torch::mps::synchronize()` and `torch::cuda::synchronize()` are full device barriers. They block the calling CPU thread until the device drains. Pay this cost once at the handoff and not at each frame. CPU tensors need no sync, so the adapter skips the drain for them.

### `stream_to_tensor` Handoff

<!-- fragment: Include `<caliper/adapters/torch.hpp>`. Supply the tensor bridge `bridge` and LibTorch tensor `t` in the instrument callback. -->
```cpp
const uint32_t caps = bridge.caps();          // tensor_bridge.v1_1, additive
auto ct = caliper::adapters::stream_to_tensor(t, caps);
```

When Caliper App grants `CALIPER_BRIDGE_CAP_STREAM_ORDERED` (caps bit 0) and the build supplies a producer stream for the device, the adapter skips the drain. It publishes that stream in `CaliperTensor.stream`, which is an `MTLCommandQueue*` on MPS and a `cudaStream_t` on CUDA. On macOS, it commits the current MPS command buffer when a queue is available and drains the device otherwise. The renderer orders its copy on the GPU after the queued work of the producer, so no CPU thread waits. Without the caps bit, `stream_to_tensor(t, 0)` is the same as `synced_to_tensor`, with byte-identical v1 behavior.

On CUDA, a NULL `stream` can be an honored handoff. The default stream of torch has the handle `nullptr` (the legacy default stream), and the NULL rung of the renderer uses that same stream. Only a producer on a non-default stream carries a non-NULL handle. Do not write assertions that assume otherwise.

### MPS Serialization

The public MPS stream calls of torch are not internally serialized. Command buffers corrupt when the frame thread drains while the training thread encodes. Thus the adapter runs the whole MPS portion of both rungs, the v1 drain and the stream handoff, as one block on the own stream dispatch queue of torch. This has two results for instrument authors:

1. Any thread can call the adapter safely. But any raw MPS or Metal call that you add must also use that dispatch queue.
2. CUDA has no such rule, because driver calls are thread-safe by contract.

## `alloc_registry.hpp`

`AllocRegistry` maps a raw device pointer back to the exportable allocation that contains it, so an adapter can hand the bridge an `(alloc, offset)` pair instead of a bare pointer. It is plain C++ with no CUDA dependency and works on every platform.

- `add(base, size, os_handle)` records an allocation by its base address, and `remove(base)` forgets it.
- `find(p, extent_bytes)` returns a `Hit` with the operating-system handle, the allocation size, the byte `offset` of `p` inside it and the `base`. It returns nothing when `p` lies outside every recorded allocation or when fewer than `extent_bytes` remain after `p`.

Every call takes one mutex, so any thread may use a registry. `ExportablePool` owns one.

## `exportable_pool.hpp`

`ExportablePool` gives an instrument tensors that the bridge can import, so a texture updates with zero copies of the data. It is instrument-side only, because [Caliper App links no ML framework](../introduction/architecture.md#design-decisions). Every failure degrades to "not pool-backed", and the caller falls back to the `stream_to_tensor` and `update_texture` path.

The class has the same public surface on every platform, and three implementations behind it:

- **CUDA** (non-macOS builds where CMake selects CUDA LibTorch in `sdk/instrument/adapters.cmake`). The pool uses a `CUDAPluggableAllocator` with `at::cuda::MemPool` from PyTorch 2.11. With an earlier version it uses `c10::cuda::MemPool`. It creates each block with a shareable handle type and registers the block in the `AllocRegistry`. It needs no CUDA toolkit link, and torch owns the CUDA context.
- **MPS** (macOS). Unified memory means that the storage of every MPS tensor already is an `id<MTLBuffer>`, so `use()` does nothing and `to_bridge` imports the storage buffer of the tensor. A tensor passed to `to_bridge` must stay alive until the pool is destroyed or the import is released. Otherwise the MPS caching allocator can hand the same buffer to an unrelated tensor while Caliper App still renders from it. The `storage_offset` of a tensor travels in the returned `offset`.
- **Neither.** Instrument code still compiles, but `ok()` is `false`, `use()` does nothing and `to_bridge` declines.

The members an instrument uses:

<!-- by hand: Only comments name some parameters of ExportablePool in sdk/instrument/platform/pool_cpu.hpp and pool_mac.hpp. -->
| Member | Meaning |
|---|---|
| `ExportablePool(device_index)` | Creates the pool. |
| `ok()` | Reports whether the pool is backed. |
| `registry()` | The pool's `AllocRegistry`. |
| `use()` | Returns a `Scope`. On CUDA, the pool receives allocations while the scope is active. You cannot copy or move the CUDA scope. The MPS and CPU implementations return an empty scope. |
| `to_bridge(bridge, t)` | Finds the block of tensor `t` and imports it into the bridge once. The pool caches each result by base address, including refusals. The call returns a `BridgeRef` of `{alloc, offset}`. It returns nothing when the tensor is outside the pool or the app declines the import. |

The returned `BridgeRef` goes to `update_texture_from_alloc` in [`caliper.tensor_bridge.v1_2`](services/caliper-tensor-bridge-v1.md). Release and import calls belong to the frame thread, and the destructor of the pool releases the imports it made. Torch may free a block from any thread. Thus the pool queues the release of the import of that block and drains the queue on the frame thread, in `to_bridge` and in the destructor.

With PyTorch 2.11 or later, a tensor can live longer than its pool. The end of the pool releases the imports, and the block of the tensor stays mapped. PyTorch releases the block when it empties its cache after the last tensor on the block is gone. The release has this order:

1. PyTorch waits for each other stream that the program recorded for the tensor with `record_stream`.
2. The pool waits for the stream that allocated the block, because `cuMemUnmap` does not wait for the operations on it.
3. The pool unmaps the block, frees its address range and closes its shareable handle.

The last release can come from any thread. It needs the CUDA driver and the primary context of the device, and the pool makes that context current for its wait. The pool and PyTorch share the block table and the driver functions, thus both stay valid until the last release. If the wait fails, the device reported an error. The block then stays mapped, the pool reports nothing, and PyTorch reports the error at its next call.

At the end of the process, CUDA can shut down before the last tensor ends. PyTorch then makes no CUDA call for the blocks that it still holds, and the pool makes none either. The driver returns the memory with the process.

Before PyTorch 2.11, a tensor must not live longer than its pool. PyTorch 2.11 is the first version that owns the free function of a pool and calls it for each block. LibTorch 2.5.1 never calls it. Thus the destructor waits for all work of the device and then unmaps all blocks. This rule for 2.5.1 comes from the source of PyTorch, and no test runs it.

[MNIST Example](mnist-example.md#live-views) passes CPU mosaics to `caliper::adapters::to_tensor` for texture updates. Other instruments can use `ExportablePool` to share GPU allocations. The platform differences are in [Torch per Platform](torch-per-platform.md).

## `obj.hpp`

`caliper::obj` is a small Wavefront OBJ loader, with no dependency beyond the standard library.

- `load(std::istream&, Mesh&, std::string* error)` and `load_file(path, Mesh&, std::string* error)` return `true` on success. On failure the loaders return `false` and clear the output. If you supply an error string, parse errors include the line number. An open failure identifies the file. The loaders require three finite coordinates for each position and normal and two for each texture coordinate. They ignore extra fields on these lines. They reject invalid face indices, faces with fewer than three vertices and files without faces.
- `Mesh` holds `positions` (vertex count by 3), `normals` (by 3), `uvs` (by 2) and triangulated `indices`, plus `has_normals` and `has_uvs`. The loader deduplicates vertices on their position, texture and normal index triple, so a mesh with hard edges or seams has more vertices than the file has positions. A missing normal or UV reads as zero, and the flags say whether the whole mesh had them. The loader fan-triangulates polygons.

The loader does only OBJ. glTF and other asset formats are not supported.

## `orbit_camera.hpp`

Header-only orbit-camera math in `caliper::adapters` keeps drawing and picking on one eye computation, thus a pick ray lands where the draw put the pixel.

- `V3` with `+`, `-`, scalar `*`, `dot`, `cross` and `normalized`. A zero-length vector normalizes to world up, so no call produces NaN.
- `look_at(eye, at, up, m)` writes a right-handed, column-major view matrix.
- `perspective(fovy, aspect, near, far, m)` writes a Vulkan-style projection with depth in `[0, 1]`. It does not flip Y, because the negative-viewport convention of the backend supplies the up direction.
- `orbit_eye(azimuth, elevation, distance, target)` returns the eye position. The azimuth sweeps the horizontal ring, the elevation lifts toward world up and the distance is the radius.
- `cursor_ray(eye, target, fov_deg, aspect, ndc_x, ndc_y)` returns the normalized world-space ray through a point in normalized device coordinates, with +y up.
- `kOrbitPi` is the constant the camera code uses.

## `torch.hpp` Source

```cpp
--8<-- "sdk/instrument/include/caliper/adapters/torch.hpp"
```

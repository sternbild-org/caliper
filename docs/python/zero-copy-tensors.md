# Zero-Copy Tensors

A tensor moves from a training step to pixels on screen without a CPU round trip. The renderer seam is in [Rendering](../instruments/rendering.md), and the interop internals for [Windows](../development/platform-and-memory.md#windows-vulkan-and-cuda-interoperability) and [Linux](../development/platform-and-memory.md#linux-vulkan-and-cuda-interoperability) are in Platform and Memory.

```mermaid
flowchart LR
    step["Training Step"] -->|fills CaliperTensor| bridge["tensor_bridge.v1"]
    bridge -->|GPU pass, no host copy| texture["Texture"]
    texture -->|ImGui::Image| screen["Screen"]
```

An Instrument hands a tensor descriptor to the bridge, and a GPU pass turns that buffer into a texture that the frame thread draws.

## Tensor Device Selection

Caliper Py calls `__dlpack_device__()` to read the device type and index without a transfer. The generated table maps the type to a Caliper device kind. The native registry reports which operations the adapter supports at that index. This query does not consume the tensor capsule.

A local session can use a shared buffer or write a slot on the caller's stream. A stream needs access to the shared pages. The publisher waits for the completion event before it publishes the slot. The network route does not use the slot. It queues its own copy into pinned host memory.

## DLPack Exchange in Caliper Py

Use `torch.from_dlpack(array, copy=False)` to give Caliper Py a PyTorch tensor on the same device. The call shares the storage or raises an error. After the writer finishes, both arrays show the same values. The consumer keeps the storage alive when you release the source.

<!-- BEGIN generated systems behavior Device adapter -->
| Behavior | macOS | Linux | Reason |
|---|---|---|---|
| Device adapter | Use the Metal device and its command queue. | Use a CUDA context and CUDA streams on the NVIDIA device. | Metal exposes Apple GPU buffers. The CUDA driver exposes device addresses and streams on NVIDIA GPUs. |
<!-- END generated systems behavior Device adapter -->

<!-- by hand: Device and array library support depends on the external DLPack implementations and the native device adapter. -->
| Device | Libraries | Shared Storage |
|---|---|---|
| CPU | PyTorch | Local session slots |
| Metal | PyTorch on MPS and MLX | Program inputs and outputs, local session slots |
| CUDA | PyTorch and CuPy | Program inputs and outputs, local session slots with [host page tables](#linux-cuda-session) |

For the reverse direction, pass a PyTorch tensor to `mx.from_dlpack(tensor, copy=False)` on Metal or `cp.from_dlpack(tensor, copy=False)` on CUDA. Use the device and element types that both libraries support.

### Program Inputs and Snapshots

A [GPU program](../agents/gpu-programs.md) reads a contiguous device tensor in place. For example, a program can read a parameter of a model that you give to `caliper.watch`. The native importer accepts `float32`, `float16`, `bfloat16`, `int32`, `int64`, `uint32`, `uint16` and `uint8`. The program must also support the input type.

A slice can start inside an allocation. The Metal device in the test requires a byte offset that is a multiple of 256. On [Linux CUDA](../agents/gpu-programs.md#linux-cuda-inputs) the address must be a multiple of 4.

A transpose can give a tensor noncontiguous strides. The program refuses that layout with `program.import_refused`. Pass the original contiguous tensor, or call `tensor.contiguous()` yourself if you want a copy. The adapter never makes this copy. The program reads the input without a write. Give the adapter a PyTorch tensor because an export-only object such as `ReadOnlyTensorWrapper` refuses the layout check.

The [view calls](view-calls.md) accept a transpose. They take snapshots. For example, `show` copies values to a slot and `histogram` can calculate counts there. The slot shares storage with its PyTorch tensor. It holds a separate value from the source. Use the PyTorch alias for a device snapshot. For example, a direct MLX argument to `show` selects the CPU path.

The `alloc` method of the local transport returns dense `float32` or `uint8` tensors. The segment retains the bytes after the session closes. During the session, the publisher can reuse a slot after the reader releases its claim. Keep a copy if you need an independent snapshot.

### Queue Order

Complete a write before a different queue reads the storage. On Metal, evaluate lazy MLX expressions with `mx.eval` and wait with `mx.synchronize()`. For a PyTorch writer, use `torch.mps.synchronize()`.

On CUDA, a DLPack consumer can pass its stream to the producer. For an explicit wait, synchronize the stream of the writer before the handoff. A raw capsule carries no queue order.

Caliper Py waits for a Metal event or synchronizes CUDA before a program reads the input. The program finishes before Caliper Py exports its result. The local publisher waits for the snapshot writer before it publishes the slot. Finish reads in the other library before you change shared values again.

### PyTorch

<!-- fragment: Supply a script with an active Caliper Py session. -->
```python
import caliper
import torch

values = torch.arange(6, dtype=torch.float32).reshape(2, 3)
tensor = torch.from_dlpack(values, copy=False)
caliper.show(tensor, name="weights")
```

### MLX

<!-- fragment: Supply an active Caliper Py session on a Mac with MLX. -->
```python
import caliper
import mlx.core as mx
import torch

values = mx.arange(6, dtype=mx.float32).reshape(2, 3)
mx.eval(values)
mx.synchronize()
tensor = torch.from_dlpack(values, copy=False)
caliper.show(tensor, name="features")
```

### CuPy

<!-- fragment: Supply an active Caliper Py session on Linux with CuPy and CUDA. -->
```python
import caliper
import cupy as cp
import torch

values = cp.arange(6, dtype=cp.float32).reshape(2, 3)
cp.cuda.get_current_stream().synchronize()
tensor = torch.from_dlpack(values, copy=False)
caliper.show(tensor, name="scores")
```

## Terms

Caliper App reports zero-copy only when a zero-copy path drew that frame ([Design Decisions](../introduction/architecture.md#design-decisions)). Two phrases carry strict, distinct meanings:

- **Zero-copy:** The tensor bytes do not copy into host memory and do not copy to a second GPU buffer. A GPU conversion pass, such as a colormap dispatch or buffer-to-texture write, transforms data into pixels and does not count as a copy.
- **GPU-resident, no CPU staging:** The bytes never reach host memory, but the GPU copies them at least once inside VRAM.

Host logs can also identify the render path, for example `compute-imported` or `blit-imported`. An Instrument displays "zero-copy" only when the zero-copy route executed on the current frame.

## Tensor Texture Paths

An Instrument never calls a graphics backend directly. It fills a C `CaliperTensor` struct whose `device` field names the byte location, and passes it to [`tensor_bridge.v1`](../instruments/services/caliper-tensor-bridge-v1.md). Caliper App turns the tensor into a texture through its native backend and returns an `ImTextureID` for `ImGui::Image`. The Instrument ABI names device kinds and handle types, including `CALIPER_ALLOC_HANDLE_MTLBUFFER`.

### Apple Silicon

Apple Silicon uses unified memory, where CPU and GPU share one physical RAM pool. A PyTorch MPS tensor already backs its storage with an `MTLBuffer` that Metal can sample directly. No separate VRAM exists to copy out of, so handoff is a validated pointer cast:

1. Training kernels write into the tensor storage buffer.
2. The adapter for the C `CaliperTensor` descriptor checks that the tensor is contiguous and has `storage_offset() == 0`. This descriptor has no offset field.
3. The bridge casts the handle to `id<MTLBuffer>` with zero bytes moved.
4. A GPU pass reads the buffer in place and writes the `MTLTexture`. A compute kernel maps `float32` through a colormap, and another one expands `uint8` with 1 to 3 channels. A blit copies `uint8` with 4 channels.
5. The frame thread draws that texture with `ImGui::Image` in the same frame.

<video autoplay muted loop playsinline width="1600" height="900" style="width: 100%; height: auto;" poster="../../assets/animations/zero-copy-handoff.png" aria-label="Measured Apple silicon Metal frame trace of zero-copy MPS tensor handoff across threads and GPU queues">
  <source src="../../assets/animations/zero-copy-handoff.webm" type="video/webm">
  <source src="../../assets/animations/zero-copy-handoff.mp4" type="video/mp4">
</video>

The animation replays a 20 ms frame trace from `docs/assets/animations/zero-copy-handoff/record.py` on an Apple M5 Max with PyTorch 2.15.0. Playback runs at 1/471 speed across the frame and 34 times slower inside two magnified handoff bands. Bronze marks GPU compute and Caliper zero-copy spans, while teal marks the Display Engine and the `CAMetalDrawable` frame. A worker thread trains the MNIST model on MPS while the 60 Hz host imports `fc1.weight` (4.50 MiB) without `torch.mps.synchronize()`. Across 200 recorded frames, the CPU view call takes a median of 21.2 µs and queues an `MTLSharedEvent` signal and wait. On Caliper's GPU queue, the event wait takes a median of 99.8 µs, `cmap_f32` takes 10.0 µs, and ImGui draw takes 9.7 µs.

The Metal renderer reads 4.50 MiB and writes 4.50 MiB per update with 0 copies and 0 bytes of CPU touch. Because the Mac Studio's display slept during capture, `MTLDrawable.presentedTime` returned zero, and thus VSYNC scan-out appears without a number. CUDA and Vulkan paths get figures when someone traces them on real hardware.

### Windows NVIDIA Path

A discrete GPU separates VRAM from host RAM across PCIe. Zero-copy on Windows requires the data to remain in VRAM while CUDA and Vulkan access the same allocation.

PyTorch's default caching allocator does not create exportable allocations, so Vulkan cannot import an arbitrary PyTorch tensor. Instead, a CUDA kernel in PyTorch's primary context reads the tensor device pointer and writes directly into an exportable Vulkan image that Caliper allocates. Update rungs and timeline semaphore synchronization are documented in [Platform and Memory](../development/platform-and-memory.md#windows-vulkan-and-cuda-interoperability).

Caliper App needs no CUDA toolkit install. It loads the CUDA driver interface dynamically from `nvcuda.dll`, and the GPU driver supplies the Vulkan loader.

### Linux NVIDIA Path

The Linux path has the same two parts as the Windows path. A CUDA kernel reads an ordinary PyTorch tensor and writes a Vulkan image that Caliper allocates. Vulkan reads a tensor of an exportable pool from the imported allocation. A file descriptor carries each shared allocation and each timeline semaphore between the two drivers. Caliper loads the CUDA driver interface from `libcuda.so.1` and needs no CUDA toolkit for this path.

### CPU Tensors

For any CPU tensor, the bridge stages pixels through host memory. The native bridge applies a colormap to mapped values on the CPU and uploads RGBA pixels once. WebGPU can upload the floats and apply the colormap on the GPU. Instrument ABI, texture behavior, and visual output match GPU paths with one added staging upload. Windows and Linux use this path when Vulkan initializes without CUDA interop pairing. When neither Metal nor Vulkan can initialize, Caliper refuses to start and prints the cause rather than falling back to software rendering ([No Fallback Renderer](../instruments/rendering.md#no-fallback-renderer)).

## Linux CUDA Session

A local Python session uses shared snapshot slots when the CUDA device supports pageable memory access and uses host page tables. The Linux wheel supplies the POSIX client. Caliper reserves space for each view and touches its data pages before PyTorch imports the slots. A DLPack `kDLCUDA` tensor uses the address of its slot in the mapping on the source tensor's CUDA device.

The producer writes the snapshot and its range with PyTorch operations on the calling thread's CUDA stream. The publisher polls a `torch.cuda.Event` on that stream and publishes the slot after completion. A CPU reader in another process can then read the shared bytes. An unsupported CUDA device skips the local snapshot. An active network route still takes its own snapshot.

A [GPU program](../agents/gpu-programs.md#linux-cuda-inputs) of a Linux script reads each CUDA input at its own address, with no copy and no special allocation. Its outputs are in host memory that the script registers with CUDA.

A local CUDA series uses the CPU path. Caliper detaches the CUDA value, copies it to the CPU, converts it to float32 when necessary, and appends it to the single shared slot. A later append can update that slot before the next publish. The snapshot claims protect separate slots, and the series format has no claim that protects a later append. A Metal series can append on MPS.

## Data Crossings per Path

<!-- by hand: The tensor bridge in src/runtime/tensor_bridge and the renderer backends in src/runtime/renderer select the copy and conversion operations for each allocation. -->
| Path | Host Copies | GPU Copies | Conversion Work |
|---|---|---|---|
| Metal, supported MPS tensor | 0 | 0 | Compute pass (`f32` colormap, `u8` with 1 to 3 channels) or blit (`u8` with 4 channels) reads buffer in place |
| Metal, imported allocation | 0 | 0 | Pass reads imported `MTLBuffer` at a byte offset |
| Vulkan with CUDA, direct path | 0 | 0 | CUDA kernel reads tensor in place and writes Vulkan image |
| Vulkan with CUDA, buffer path (Windows) | 0 | 1 | Copy into shared buffer, then Vulkan pass (fallback and offscreen canvas) |
| Vulkan with CUDA, `alloc_shared` | 0 | 0 | Instrument kernels write the shared buffer directly, then the direct path or a Vulkan pass converts |
| Vulkan with CUDA, exportable pool | 0 | 0 | Bridge imports pool block once and reads at a byte offset |
| Any CPU tensor | 1 (staging) | 0 | One upload. WebGPU can apply the colormap on the GPU |

`alloc_shared` behaves differently on each platform. On Vulkan it returns device storage when the renderer can allocate a shared device buffer. Otherwise the bridge supplies CPU storage. On Metal it returns a CPU vector in unified memory, which is zero-copy for CPU writers while GPU writers use the standard MPS path.

## Sync Ladder

The sync ladder defines when the renderer can safely read tensor bytes. Two rungs negotiate at run time when the Instrument queries bridge capabilities:

<!-- fragment: Supply the instrument host, its tensor bridge and the LibTorch tensor t. -->
```cpp
uint32_t caps = bridge.caps();                          // caliper.tensor_bridge.v1_1
auto ct = caliper::adapters::stream_to_tensor(t, caps);
```

- **Drain:** For an MPS tensor, `synced_to_tensor` synchronizes MPS before handoff. For a CUDA tensor, it calls `torch::cuda::synchronize()` on the current device. A CPU tensor needs no device barrier. `stream_to_tensor` uses this function when capability bit 0 is absent. A null stream alone does not prove a drain because the default CUDA stream can also be null.
- **Stream-ordered (`CALIPER_BRIDGE_CAP_STREAM_ORDERED`):** If the MPS queue is unavailable, the adapter drains the device. The adapter sets `CaliperTensor.stream` to the producer's `MTLCommandQueue*` on MPS or `CUstream` on CUDA. The renderer orders GPU reads after producer kernels with an `MTLSharedEvent` on Metal or a shared timeline semaphore on Vulkan with CUDA. A synchronous fallback can wait on the CPU.

Metal always grants the stream-ordered rung. Vulkan requires device pairing, timeline support and event support from the device adapter. An individual texture can still require a synchronous update.

PyTorch's public MPS stream functions are not thread-safe, and concurrent handoff during kernel encoding can corrupt command buffers. Both MPS rungs thus run inside a single serialized block on PyTorch's stream dispatch queue, and custom MPS adapters must follow the same rule. CUDA driver calls are thread-safe by contract and need no extra serialization.

A `NULL` stream on CUDA still forms a valid handoff because `CUDAStream::stream()` returns `nullptr` for the legacy default stream. The renderer orders against that default stream. Pin a non-default CUDA pool stream to test explicit stream channels.

### Stream-Ordered Rung Benefits

The stream-ordered rung does not speed up a training loop that already synchronizes every step, such as a loop with `loss.item()`. Its primary gain is that the frame thread stops stalling on the training queue.

Two practices keep frame times smooth. Keep I/O off the frame thread, because Caliper App forbids blocking I/O there ([Frame Loop](../introduction/architecture.md#frame-loop)). Create each texture once and reuse it with `update_texture`, because updates cost far less than allocations.

## Imported Allocations

An imported allocation lets an Instrument export a device memory block once and lets Caliper App import it once. Subsequent texture updates address sub-tensors by allocation ID plus byte offset through [`caliper.tensor_bridge.v1_2`](../instruments/services/caliper-tensor-bridge-v1.md). This mechanism is opt-in per allocation.

On Windows and Linux, an Instrument allocates CUDA tensors from `caliper::adapters::ExportablePool`, a PyTorch `MemPool` backed by `cuMemCreate` shareable handles. Caliper App imports each block into Vulkan on first use, and `update_texture_from_alloc` runs the colormap or blit pass directly at the tensor byte offset. Tensors from PyTorch's default allocator remain unshareable and take the standard update path.

On Metal, handle kind `CALIPER_ALLOC_HANDLE_MTLBUFFER` passes an in-process `id<MTLBuffer>` directly with no OS handle export. The renderer retains a strong reference, verifies device ownership, and rejects undersized buffers. On MPS, `ExportablePool` requires contiguous tensor storage and a valid buffer that the bridge can import. Keep the source tensor alive until the import releases. Without a live tensor, the MPS allocator can reuse that buffer while Caliper App draws it.

An update can return `false`, an import can return ID zero, and `to_bridge` can return an empty optional. Refusals cover missing capabilities, rejected imports, misaligned offsets, out-of-bounds windows, and released IDs. Allocation IDs never reuse, and a refusal never corrupts pixels or crashes. Do not overwrite imported bytes until the next texture update completes.

## Derived Graphics

An Instrument can compute derived graphics from live training state directly on the GPU. Dense grids such as heatmaps, feature maps, and attention matrices cross the bridge as textures. Small coordinate arrays plot through ImPlot and ImPlot3D without zero-copy overhead, and tokens or labels draw as styled text. All routes compose inside one panel, while zero-copy handles the heavy tensor payloads.

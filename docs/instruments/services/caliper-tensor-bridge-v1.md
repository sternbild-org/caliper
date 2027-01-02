# caliper.tensor_bridge.v1, v1_1 and v1_2

The service ids are `caliper.tensor_bridge.v1`, `caliper.tensor_bridge.v1_1` and `caliper.tensor_bridge.v1_2`. The bridge
turns a `CaliperTensor` into a live texture in the current frame, and the texture stays GPU-resident on the native
backends. Version v1_1 adds stream-ordered handoff, and v1_2 adds imported device allocations.

## `caliper.tensor_bridge.v1` Calls

<!-- c-api calls sdk/instrument/include/caliper/services/tensor_bridge_v1.h -->

## Types

<!-- c-api types sdk/instrument/include/caliper/services/tensor_bridge_v1.h level=3 -->

## Ids

<!-- c-api ids sdk/instrument/include/caliper/services/tensor_bridge_v1.h -->

## Semantics

A compatible device path can update the texture without a CPU round trip. A device adapter can also copy data to the CPU. Instrument ABI exposes handle kinds such as `CALIPER_ALLOC_HANDLE_MTLBUFFER`. The renderer implements the import (see [Rendering](../rendering.md)). The cost of each path is in [Zero-Copy Tensors](../../python/zero-copy-tensors.md).

### Acceptance Rules

Caliper App validates every tensor before it becomes a texture. A violation returns `0` or `false`. In an in-process host, bridge checks write the reason through `caliper.log.v1`, while an instrument process writes it to standard error. Unknown texture ids in `update_texture` and null pointers in `update_texture` or `alloc_shared` return `false` without a bridge log line. Renderer refusals in `update_texture` or `update_texture_from_alloc` also return `false` without a bridge log line. When Vulkan reports a device refusal, it writes each reason once to standard error.

The bridge never misinterprets bytes into a wrong texture. The shipped gate accepts two input forms:

- **2-D `(H,W)` `f32`** goes to `texture_from_tensor_mapped`, colormapped through a built-in table that scales
  `[vmin,vmax]` to `[0,1]`.
- **3-D `(H,W,C)` `u8`** with 1 to 4 channels goes to `texture_from_tensor` with no colormap. One channel is gray.
  Two channels are red and green, and blue is 0. Three channels are red, green and blue. Four channels are red, green,
  blue and alpha. Alpha is 255 for a tensor with fewer than four channels.

The tensor must also be **contiguous** (row-major, no gaps). Its device must be CPU, the active backend device, or a device with a registered adapter. The active backend device is Metal on macOS, CUDA on Windows and Linux with paired interop, and CPU in other cases. On Windows, a `u8` tensor on the CUDA device needs four channels. On Windows and Linux, a `u8` image in an [imported allocation](#calipertensor_bridgev1_2-imported-allocations) needs four channels. The instrument-side [torch adapter](../adapters.md) enforces the mirror of these rules
before the tensor reaches the app. It rejects a bad tensor and never copies it silently.

### Frame Thread Only

Every bridge entry point is frame-thread-only. Unlike [`caliper.metrics.v1`](caliper-metrics-v1.md), which a job thread
may call, the bridge touches renderer state and must be called from the instrument's `frame()`. In the usual pattern the
training worker snapshots weights under a mutex and never calls the bridge. The frame thread reads that snapshot and
does every upload. The frame thread owns the textures and releases them after the job wait and before renderer teardown.

### Per-Backend Behavior

The instrument code is identical on every backend. The place where staging happens differs, and the device-path string that
the renderer reports says which path ran.

<!-- by hand: These paths depend on device capabilities and runtime fallbacks. No declaration lists their order. -->
| Backend | Path | Staging |
|---|---|---|
| Metal (macOS default) | A device compute pass (f32 with a colormap, u8 with 1 to 3 channels) or a blit (u8 with 4 channels) reads the MPS `MTLBuffer` in place | None |
| Vulkan with CUDA (Linux) | A CUDA kernel reads the tensor and writes the Vulkan image (`direct-cmap`, `direct-blit`). A failed device update returns to the caller | None |
| Vulkan with CUDA (Windows default) | Tried in order: a CUDA kernel reads the tensor and writes the Vulkan image (`direct-cmap`, `direct-blit`), then a Vulkan pass from a shared buffer (`compute`, `blit`). Only data outside that buffer needs a copy. A failed device update returns to the caller | None on the first two rungs, and no in-VRAM copy on the direct rung |
| Supported CPU tensors | The bridge uploads converted RGBA pixels or passes mapped floats to a renderer that accepts them | The instrument supplies tensor data |

Platform and Memory describes the [Windows ladder](../../development/platform-and-memory.md#windows-vulkan-and-cuda-interoperability) and the [Linux paths](../../development/platform-and-memory.md#linux-vulkan-and-cuda-interoperability).

!!! note "One tensor cannot be both"
    A device update can read the input directly or copy it into a shared buffer. For a device without a direct path, a registered adapter can copy a tensor to CPU memory synchronously if the tensor has no stream. An ML instrument can hand over the training-device tensor first. If the
    create returns `0`, it relocates the tensor to CPU and the bridge stages it. The instrument does no pixel work on
    either path, because the bridge's accept or reject drives the choice.

### Texture Lifecycle

Create the texture once on the first snapshot and call `update_texture` after that, as [MNIST Example](../mnist-example.md#live-views) does. Do not recreate a texture per
frame, because creating a texture costs far more than updating one.

!!! warning "The range is pinned in v1"
    `update_texture` has no colormap-range channel, so the `[vmin,vmax]` of a colormapped texture is fixed at creation.
    Pin a symmetric RdBu range at the first snapshot. Learned filters still visibly sharpen, because the structure
    changes and not only the scale, and the UI should say so. The bridge does not recreate the texture per snapshot to
    re-range, because that would break create-once.

### `alloc_shared`

`alloc_shared` allocates a tensor buffer for texture updates. The instrument wraps `out_tensor->data` (for
example with `torch::from_blob`) and writes into it. Call `update_texture` to transfer or convert the buffer contents into pixels.
Free the memory with `free_shared`. On Linux with CUDA, the next texture of the same size can take the memory. Thus start no write after the last `update_texture`, or wait for the write before you call `free_shared`. The result depends on the backend:

- **Vulkan with CUDA** returns a tensor on `CALIPER_DEV_CUDA` if shared allocation succeeds. If device allocation is unavailable, the bridge can supply a CPU buffer. For device storage, kernels write the shared buffer in place. On Windows, a CUDA update of a `u8` image requires four channels even if allocation accepted fewer.
- **Metal** returns a CPU vector in unified memory. CPU writers can fill that vector directly. The bridge still stages its contents for the texture update.
- **Vulkan without paired interop** returns a CPU vector.

### `CaliperTextureId` Lifetime

Caliper App provides the ImGui-compatible handle of each backend. That handle is the `id<MTLTexture>` pointer on Metal and the descriptor set on Vulkan. Free ids from `texture_from_tensor*` with `release_texture`, and ids from `alloc_shared` with `free_shared`.

### Sync Model

v1 is stream-free, so `CaliperTensor.stream` is `NULL`. Correctness on device textures comes from the instrument draining
the device once at the handoff. The instrument calls `torch::mps::synchronize()` or `torch::cuda::synchronize()` through the
adapter's `synced_to_tensor`, and then calls `update_texture`. That drain is a full-device barrier, and v1_1 replaces it
with stream ordering where Caliper App honors it.

When the app vends `caliper.tensor_bridge.v1_1`, the `caps()` query reports what it honors. Metal supports stream order. Vulkan requires device pairing, timeline support and event support in the device adapter. Without the stream order flag, the adapter calls `synced_to_tensor`. With the flag, it passes the current CUDA stream or the Metal queue in `CaliperTensor.stream`. A missing Metal queue triggers a drain. The default CUDA stream can have a null handle. The
adapter side and the reasons are in [Adapters](../adapters.md) and
[Zero-Copy Tensors](../../python/zero-copy-tensors.md#sync-ladder).

## Additive Revisions

Both revisions extend the bridge under the [growth rules](../../development/compatibility-and-epochs.md#growth-rules).
Each struct keeps the same members in the same order with the same semantics, and new members go at the end. Each
revision adds one capability bit. There is no Instrument ABI epoch bump, and the earlier headers, tables, and ids stay frozen. An
instrument asks Caliper App for each id and calls `caps()`. A missing id or an unset bit means the instrument falls back to the
previous contract, never a crash.

### `caliper.tensor_bridge.v1_1` Handoff

v1_1 adds one query, `caps()`, to the six v1 operations. If Caliper App does not vend this id or leaves bit 0 unset, the v1 contract holds. The adapter drains, and `stream` stays `NULL`.

<!-- c-api calls sdk/instrument/include/caliper/services/tensor_bridge_v1_1.h -->

<!-- c-api ids sdk/instrument/include/caliper/services/tensor_bridge_v1_1.h -->

### `caliper.tensor_bridge.v1_2` Imported Allocations

v1_2 adds three entry points to the seven v1_1 members. A host without bit 1 keeps the earlier contract.

<!-- c-api calls sdk/instrument/include/caliper/services/tensor_bridge_v1_2.h -->

<!-- c-api types sdk/instrument/include/caliper/services/tensor_bridge_v1_2.h level=0 -->

<!-- c-api ids sdk/instrument/include/caliper/services/tensor_bridge_v1_2.h -->

`CaliperAllocId` is the id that `import_allocation` returns. It reuses the caches, gates and lifecycle of v1_2. The instrument side of an import is [`ExportablePool`](../torch-per-platform.md#exportablepool-opt-in).

## Instrument Process

The instrument host owns the local renderer, textures, and allocations for all three revisions. On macOS, it owns the Metal device and command queue. On Linux with Vulkan, it owns a Vulkan device and queue. Call the bridge on the instrument frame thread. The app receives the completed instrument surface.

# Rendering

Caliper renders tensors that already live on the GPU, thus its host renderer uses native graphics backends that reach device memory directly. OpenGL cannot do this on macOS because macOS deprecated OpenGL at version 4.1 and exposes no direct path to PyTorch MPS memory. Without a native GPU renderer, every macOS tensor would pay a CPU round trip before display.

```mermaid
flowchart LR
    instrument -->|CaliperTensor| bridge
    bridge -->|update| renderer
    renderer -->|CaliperTextureId| instrument
    instrument -->|ImGui::Image| ImGui
```

The instrument hands a tensor to the bridge, and the renderer updates a texture that the instrument displays through ImGui.

To preserve Instrument ABI stability, Caliper keeps all graphics backends out of the contract. The internal `HostRenderer` seam hides platform backends, and each backend updates textures in its native way. [Zero-Copy Tensors](../python/zero-copy-tensors.md) explains how a tensor reaches pixels without a CPU round trip and lists the cost of each path. Core contributors read [Graphics and Pieces](../development/graphics-and-pieces.md) for the internal `caliper_gfx` layer, Naga shaders, `ScenePieces`, and `DrawRuntime`.

A call to `tex_release` during a frame puts the texture in a queue. The renderer empties the queue after it uses the ImGui draw list. Metal and WebGPU retain the resources of a submission. Vulkan waits for completion before it destroys the texture. At shutdown, the blueprint page and the other clients release their textures before the renderer releases the device.

## Graphics Backend Independence

Instruments written in C++ render only through ImGui and ImPlot and never issue raw Metal, Vulkan, or WebGPU calls. An instrument passes a [`CaliperTensor`](tensor-and-arrow-headers.md#tensor-header) to the tensor bridge and receives an opaque `CaliperTextureId`. Caliper App keeps an internal table from each `CaliperTextureId` to a backend texture handle. Each backend supplies its own ImGui-compatible handle as this `uint64_t`, and instruments never inspect or dereference it. Because the contract hides the backend completely, backend changes require no epoch bump and no instrument rebuild.

`HostRenderer` (`src/runtime/renderer/host_renderer.h`) is a host-internal interface invisible to Instrument ABI. The app selects one platform backend at startup.

## Backends

<!-- BEGIN generated systems behavior Tensor texture update -->
| Behavior | macOS | Linux | Reason |
|---|---|---|---|
| Tensor texture update | Metal reads the MPS buffer in a compute pass or a blit. | A CUDA kernel writes the Vulkan image. The caller receives any failure. | Metal can read the buffer directly. CUDA uses an image that Vulkan exports. |
<!-- END generated systems behavior Tensor texture update -->

<!-- by hand: CMakeLists.txt, src/runtime/renderer/CMakeLists.txt and web/wasm/CMakeLists.txt select renderer sources in build rules. -->
| Backend | Renderer Sources | Update Path | Notes |
|---|---|---|---|
| Metal | `metal_renderer_mac.mm` | A compute pass (`f32` with a colormap, `u8` with 1 to 3 channels) or blit (`u8` with 4 channels) reads the MPS `MTLBuffer` in place. | Default on macOS, without CPU staging |
| Vulkan | `vulkan_renderer_win.cpp`, `linux_vulkan.cpp` and `vulkan_ui_textures_linux.cpp` | With CUDA interop, a CUDA kernel writes the Vulkan image directly ([Windows Update Ladder](#windows-update-ladder), [Linux Update Paths](#linux-update-paths)). | Default on Windows, and on Linux in a build with Vulkan. See [Platform and Memory](../development/platform-and-memory.md). |
| WebGPU | `webgpu_renderer.cpp` | A WGSL compute pass applies a colormap to the CPU snapshot and writes the texture. | Caliper JS in the browser only, from `web/wasm` ([WebGPU Backend](#webgpu-backend)) |

Vulkan supplies the Windows app interface and tensor textures without a scene draw path. Metal is the sole desktop backend on macOS, and Vulkan is the sole desktop backend on Windows. [No Fallback Renderer](#no-fallback-renderer) defines behavior when a backend cannot start. Every backend produces byte-identical pixels for the same tensor, and the graphics test suite compares backend readbacks against the CPU reference conversion.

## Scene Programs

Metal on macOS and Vulkan on Linux use one compiler per device. The worker prepares the shader functions and pipelines for a scene. The frame thread takes the complete objects and draws each pass before it shows the picture. A new program revision replaces the previous request. Views on the same device share a request for the same program.

The device keeps the results for all built-in shape programs, the key mask and the selection colormap. The first scene, the first check and a headless shot all wait for these results. Each tree change then updates the shapes and highlights in the same frame. The blueprint programs change together after the last result. A refusal counts as a result. The frame thread can still create pipelines for tensors and images.

A window can draw another frame and answer commands while a program compiles. The command `capture.frame` returns the picture in the window. The commands `panel.render` and `blueprint.check` require the requested picture. The queue keeps the read until the worker returns a result. The frame thread then repeats the offscreen check with its own copy of the input. Only the draft that passed the check can appear.

A headless shot waits for the requested programs before it reads the pixels. A viewer dump uses the scene on the screen. While a replacement compiles, that scene follows the camera, the panel size and the data step.

<!-- BEGIN generated systems behavior Region selection -->
| Behavior | macOS | Linux | Reason |
|---|---|---|---|
| Region selection | Set the mask in the region pass. | Compute the keys first. Use a separate Vulkan pass to set the mask. | The Vulkan shader needs checked atomic operations that Naga cannot emit for indexed access in SPIR-V. |
<!-- END generated systems behavior Region selection -->

On Windows, the Vulkan renderer supplies the app interface and tensor textures. It has no scene programs. WebGPU creates the program on the main thread because the native worker runs only in the desktop app. The CUDA producer creates its own kernels to supply data for the renderer.

## No Fallback Renderer

Caliper uses Metal on macOS and Vulkan on Windows. On Linux, a build with Vulkan uses the native Vulkan renderer. Caliper JS uses WebGPU. Caliper has no native fallback renderer because the OpenGL renderer no longer exists.

Caliper refuses `CALIPER_RENDERER=gl` before it creates a renderer because `gl` requests OpenGL. On Linux with Vulkan, the message tells you to unset the variable to use Vulkan. If the build includes neither Metal nor Vulkan, Caliper cannot select a native renderer.

A renderer can fail to start if a virtual machine lacks GPU access or a driver fails. `HostRenderer::start_error()` gives the cause, such as `no Metal device` or `no Vulkan device with a graphics queue`. On Linux with Vulkan, the message ends after the cause. On macOS and Windows, it also states that no fallback renderer exists.

Caliper App and `caliper shot` print the refusal to standard error and exit with code 1. The prefix `caliper: shot cannot draw offscreen:` identifies the offscreen operation. In Caliper C++, `caliper_core_create` logs a selection failure and returns `NULL`. If the renderer cannot start, `caliper_core_attach_canvas` returns `0` and `caliper_core_last_error` gives the refusal. The core stays usable.

On macOS and on Linux with Vulkan, Caliper App starts a separate process for each library instrument. If the renderer in that process cannot start, the app quarantines the instrument. The [instrument row](../reference/refusal-messages.md#process-messages) shows the reason from `HostRenderer::start_error()` without a prefix or a fallback notice.

[Refusal Messages](../reference/refusal-messages.md#renderer-refusals) lists the messages for each entry point. The test variable `CALIPER_TEST_RENDERER_FAIL=1` forces `HostRenderer::init()` and `canvas_init()` to fail before device access. Thus tests can check the refusals even when the GPU works.

## WebGPU Backend

Caliper JS compiles the native view layer to WebAssembly, and `src/runtime/renderer/webgpu_renderer.cpp` runs it behind `HostRenderer` through standard `webgpu.h`. The custom elements of Caliper JS, the blueprint page of Caliper Web, and `web/wasm/demo.html` run this WebGPU module in the browser. The TypeScript `<caliper-view>` element uses Canvas 2D when the WebGPU module does not run ([Renderer Selection](../web/browser-elements.md#renderer-selection)). The renderer owns only the canvas surface, the frame loop, and ImGui calls through `imgui_impl_wgpu` with nearest sampling for magnified heatmap cells. Every live-view resource and draw passes through the [Graphics Layer](../development/graphics-and-pieces.md#graphics-layer), whose WebGPU backend (`src/compute/gfx/webgpu_backend.cpp`) shares the renderer's device and queue:

- **Textures:** Image and heatmap views use layer `RGBA8` textures. Because browser snapshots arrive in host memory, the bridge calls `tex_update_mapped_from_host` (native backends leave this hook `false`). The renderer uploads values to a layer buffer and dispatches one WGSL compute pass (`src/gpu/shaders/webgpu_programs.h`) whose threshold tests match `map_f32_to_rgba8` byte for byte.
- **Points:** The points view draws through `points@1` on the graphics layer, identical to native Metal. Because browsers cannot import host memory in place, the backend copies each payload buffer, counts its bytes, and reports `points-cpu-staged` ([Points View](../development/graphics-and-pieces.md#points-view)).
- **Lifetimes:** The layer destroys a released texture after its final submit completes. It also holds the texture view until frame end so ImGui drops temporary bind groups first. Module self-checks use asynchronous layer readbacks.

`WebGpuBackend` implements the full `caliper_gfx::Backend` contract on `webgpu.h`. It keeps power-of-two buffers in a spare pool with at most 16 buffers and a byte budget that depends on the device buffer limit, explicit bind group layouts, and render and compute pipelines. It also supports a per-submit uniform arena, 32-bit indexed draws, depth, all three blend modes, and the `RG32Uint` pick target. It respects default and compatibility-mode WebGPU limits and collects asynchronous shader, pipeline, and submit errors in `device_errors()`. The browser renderer refuses device tensors, imported GPU memory, and embed canvases (`web/wasm/README.md`). Caliper App screens also render through ImGui with no direct calls to a graphics backend.

## Pixel-Space Contract

Instruments written in C++ never call graphics backends directly. They describe UI layouts through ImGui and hand tensors to [`caliper.tensor_bridge.v1`](services/caliper-tensor-bridge-v1.md). That service isolates every platform difference across Metal, Vulkan, and CPU staging. Metal and Vulkan run device compute or blit passes, while CPU tensors and non-device renderers use CPU staging. As a result, one instrument binary executes identical code across all backends.

## Windows Update Ladder

With paired CUDA interop, Windows Vulkan tests two device rungs for each CUDA tensor and runs the first rung that accepts it. `HostRenderer::last_device_path()` reports the selected device path.

1. **Direct** (`direct-cmap` for `f32`, `direct-blit` for `u8`): A CUDA kernel on the producer stream writes the Vulkan image in place. This rung uses zero copies and no Vulkan compute pass.
2. **Buffer** (`compute` or `blit`): A shared allocation can supply the buffer directly. Other inputs require a copy into the shared buffer, and a Vulkan pass populates the image. This rung handles offscreen canvases and tensors that the direct path refuses.
3. **CPU Staging:** The bridge converts the tensor on the CPU and uploads `RGBA8` bytes. This path serves CPU-resident tensors and stream-free CUDA tensors when CUDA interop is unavailable.

Every rung produces output byte-identical to the CPU reference. When Direct refuses a tensor, the backend uses Buffer, and if Buffer also fails, the update returns `false`. The backend logs each reason once when it first happens ([Design Decisions](../introduction/architecture.md#design-decisions)).

## Linux Update Paths

The Linux renderer pairs with the CUDA device that has the same UUID as its Vulkan device. It has one device path for each source of values, and `HostRenderer::last_device_path()` reports it.

- **CUDA tensor** (`direct-cmap` for `f32`, `direct-blit` for `u8` with 1 to 4 channels): A CUDA kernel on the stream of the producer reads the tensor in place and writes an image that Vulkan shares.
- **Imported allocation** (`compute-imported` for `f32`, `blit-imported` for `u8` with 4 channels): A Vulkan program reads the allocation at a byte offset and writes the texture.
- **CPU tensor:** The bridge converts the tensor on the CPU and uploads `RGBA8` bytes.

A tensor can come with a CUDA stream. The update then starts behind the work of that stream, and neither the instrument nor the frame thread waits. If the devices cannot share images and events, the renderer grants no stream order and no import. The bridge then copies each CUDA tensor without a stream through host memory. [Platform and Memory](../development/platform-and-memory.md#linux-vulkan-and-cuda-interoperability) gives the details.

## One-Way Data Flow

Data flows strictly from tensors to pixels to ImGui ([Design Decisions](../introduction/architecture.md#design-decisions)). Caliper provides no render-to-tensor interface, performs no hot-path readback, and allows no custom shader injection from C++ instruments. `HostRenderer::debug_readback_rgba8()` exists strictly for test verification. Model loops always read their own tensors and never read renderer outputs.

Three tasks belong inside the instrument rather than the renderer of Caliper App:

- **Static Assets:** The instrument parses CAD, OBJ, or glTF files and fills vertex and index tensors, while the app never handles asset formats.
- **Picking and Selection Math:** Custom C++ instruments cast rays against their own tensors instead of host geometry queries.
- **Annotations and Overlays:** ImGui draws labels and heads-up displays directly over the view image.

## Copy Counters and Frame Statistics

Caliper App counts every copy of tensor or geometry data along the display path, and the Metal renderer records optional frame and GPU durations. These counters verify that zero-copy routes remain at zero copies and that renderer edits keep GPU times bounded.

Copies include host-to-GPU uploads (staged CPU textures, native or browser CPU point imports, and browser host colormaps) and host staging copies. They also include VRAM-to-VRAM copies (the Windows Vulkan buffer rung), network snapshot slot copies, series or histogram apply copies, and payload readbacks. An update pass that turns a payload into pixels is not a copy ([Zero-Copy Tensors](../python/zero-copy-tensors.md#terms)). Examples include a colormap dispatch, an `RGBA8` blit into a texture, or a draw pass. Colormap lookup tables do not count as tensor data.

`HostRenderer::copy_count()` tracks total copies and bytes, while the core tracks per-view and per-frame counts. Counters stay enabled at all times and cost two integer additions per copy (zero on zero-copy routes). Counts belong to the process that renders. A Caliper Py producer takes one snapshot into its slot ([Live Streaming](../python/live-streaming.md#snapshot)), and the viewer reads that slot in place. Thus a shared-memory or in-process heatmap counts zero copies in the viewer.

<!-- by hand: HostRenderer counts copies in the renderer backends. The tensor bridge, live_core.cpp and embed_views.cpp determine the transfers and payload sizes for each update. -->
| Route | Copies per Update | Bytes |
|---|---|---|
| MPS tensor, imported allocation, shared-memory slot, in-process window slot | 0 | 0 |
| CUDA tensor on the direct path | 0 | 0 |
| Points from an `MTLBuffer` (across repeated redraws) | 0 | 0 |
| CPU tensor to a heatmap or image view (`caliper_core_view_tensor` or bridge texture) | 1 | `width * height * 4` |
| CPU points payload (layer copy at import, native or browser) | 1 per buffer | `N * 12`, plus `N * 4` for values |
| Browser heatmap (`tex_update_mapped_from_host`) | 1 | `width * height * 4` |
| Network snapshot (`caliper_core_live_attach_url`) | 1 into its slot | Payload and values |
| Series and histogram values | 1 at apply (network adds received values) | Values |
| Vulkan buffer rung | 1 inside VRAM, or 0 for a shared buffer in place | Tensor bytes for the copy |

The graphics layer records the GPU time for each Metal submission in a completion handler. A queue wait can end before this handler runs. `Backend::submit_gpu_ms` reports when the result for a serial is ready. Equal start and end timestamps give a valid sample that adds zero to the sum.

When `CALIPER_METAL_STATS` is set, the Metal renderer records frame intervals, GPU durations (`GPUStartTime` to `GPUEndTime`), and update counts per path. GPU durations cover texture updates, view draws (`HostRenderer::note_draw_gpu_ms`), and frame passes. Without that variable, the renderer adds no completion handlers and records zero samples. At shutdown it prints one nearest-rank percentile summary beside its copy count, in the same format as `CALIPER_VULKAN_STATS`:

<!-- output: Metal renderer at shutdown. -->
```text
[metal] stats: 364 frames, ms p50 20.10 p99 21.21 max 348.49; updates compute 2 compute-imported 478;
gpu ms update p50 0.014 p99 0.114 max 0.270 (480), view draw p50 0.119 p99 0.390 max 0.528 (239),
frame p50 0.116 p99 0.472 max 0.924 (364); copies 224 (344024 bytes)
```

The first frame usually sets `max` because pipeline compilation runs there. Caliper Viewer (`caliper-viewer --stats`) enables Metal statistics and prints a summary line every 2 s. That line reports window copy counts, frame percentiles, GPU percentiles (`gpu_update_ms_p50`, `gpu_draw_ms_p50`, `gpu_frame_ms_p50` with `p99` and `_n`), per-path `upd_<path>` counts, `now_ns`, and per-view copies. In Caliper Py, `view_info` and `live_view_info` return `copies`, `copy_bytes`, `last_copies`, and `last_copy_bytes`. The native `Core` method `frame_stats(reset)` returns core frame and GPU statistics. In `tools/bench/`, `bench_live.py` and `bench_show.py` report these metrics on rows with a viewer or canvas (`tools/bench/README.md`).

## Metal Queue Commit Ordering

The Metal renderer submits tensor updates and frame draws to one `MTLCommandQueue`. Because Metal starts command buffers on a single queue in commit order, the queue solves three synchronization problems automatically:

- **Draw After Update:** The instrument commits each tensor update during `frame()`, before Caliper App commits the frame command buffer. Thus the frame samples finished texels with no extra barrier.
- **Resource Lifetime:** Each command buffer retains referenced Metal resources until completion, thus a released buffer or texture stays alive while in flight.
- **Rapid Re-Update:** Successive updates to one texture commit as ordered command buffers on the same queue and execute serially.

As a result, the Metal renderer needs no per-texture sync objects, no back-pressure waits, and no wait queue. `MTLSharedEvent` appears only across a second queue when stream-ordered producer handoff runs ([Zero-Copy Tensors](../python/zero-copy-tensors.md#sync-ladder)). Other CPU waits occur only in readbacks, offscreen canvases, and rare fallbacks rather than the update path.

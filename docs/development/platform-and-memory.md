# Platform and Memory

Caliper renders GPU-resident tensors without CPU staging on Apple Silicon Metal and on NVIDIA Vulkan for Windows and Linux. It also streams local snapshots over POSIX shared memory and enforces strict host and model memory caps. This page covers platform renderers, Windows hardware verification, shared-memory layout, runtime call costs, DuckDB sizing, and interpretability memory guards.

## Telemetry Interfaces

A platform provider selects the sensors that it can read. The descriptions in `src/core/platform/system_feed.h` give each shared channel its identifier, name and unit. The provider registers the channels in the [feed store](../instruments/services/caliper-feed-v1.md) before it starts its sampler.

Set `CALIPER_MOUSE_LOG` to a file path for a tab-separated mouse trace. The recorder matches GLFW callbacks to ImGui events by ID. It records input consumption and the first camera change after each press. On macOS, AppKit supplies the native event type, position and time. The Mac trace also includes pressure events.

On Linux, the trace uses `steady_clock` seconds from the callback onward. GLFW does not pass the native event time or an AppKit type. Thus the Linux trace omits `event_s` and `ns_type`. The first comment gives the clock and the reason for the missing time.

The Linux column `position_source` identifies the window coordinates. A motion callback supplies `motion`. For a button, `cursor_query` gives the X11 position at callback time, which can differ from the position of an earlier queued event. On Wayland, `last_position` gives the last position from the compositor. A scroll callback supplies only offsets, thus its position is `unavailable`.

The renderer uses `FrameStatistics` for frame intervals, update counts and GPU times. The frame thread owns the counters. A completion handler keeps a reference to the GPU samples until the work ends. A reset starts a new measurement window and keeps the totals for the run.

## Metal Unified Memory

Apple Silicon shares physical memory between the CPU and GPU. The Metal adapter checks each tensor range and retains its `MTLBuffer`. The buffer can have a byte offset. The renderer reads the same bytes for a colormap pass, an expansion of `u8` channels or a blit. The adapter gives the CPU an address only for CPU-visible storage.

The Metal backend submits tensor updates and frame draws onto one `MTLCommandQueue`. Because Metal starts command buffers on one queue in commit order, draw passes always sample finished texels. Released resources stay alive until completion, and rapid re-updates serialize without per-texture sync objects. An `MTLSharedEvent` enters only when a stream-ordered producer passes a second queue in `CaliperTensor.stream`. See [Rendering](../instruments/rendering.md#metal-queue-commit-ordering) and [Zero-Copy Tensors](../python/zero-copy-tensors.md#sync-ladder) for the full handoff contract.

Set `CALIPER_METAL_STATS` to any value to record frame intervals, command-buffer GPU times, and update counts per path. Metal reads `GPUStartTime` and `GPUEndTime` for texture updates, view draws, and frames. When `CALIPER_METAL_STATS` is unset, Metal omits statistics samples. Other completion handlers can still run. At shutdown, the renderer prints one summary line to stderr beside copy counters.

<!-- output: Metal renderer at shutdown. -->
```text
[metal] stats: 364 frames, ms p50 20.10 p99 21.21 max 348.49; updates compute 2 compute-imported 478;
gpu ms update p50 0.014 p99 0.114 max 0.270 (480), view draw p50 0.119 p99 0.390 max 0.528 (239),
frame p50 0.116 p99 0.472 max 0.924 (364); copies 224 (344024 bytes)
```

[](){#vulkan-and-cuda}
## Windows Vulkan and CUDA Interoperability

On Windows with an NVIDIA GPU, Caliper App renders through Vulkan (`src/runtime/renderer/platform/vulkan_renderer_win.cpp`) and shares VRAM with CUDA. The app loads the CUDA driver interface from `nvcuda.dll` at run time (`src/compute/device/cuda/cuda_driver.h`) and loads the Vulkan loader (`vulkan-1.dll`) through `volk`. Thus a build requires neither the CUDA Toolkit nor a preinstalled `Vulkan-Headers` package. A machine without an NVIDIA GPU runs the same binary through CPU-staged Vulkan paths.

```mermaid
flowchart LR
    t[Torch Tensor] -->|kernel writes image| img[Vulkan Image]
    t -->|copy| buf[Shared VkBuffer]
    buf -->|Vulkan pass| img
    t -->|CPU convert and upload| img
    img -->|ImGui samples| screen[Screen]
```

### Device Pairing

Vulkan and CUDA enumerate devices independently, thus Vulkan accesses a CUDA tensor only when both drivers identify the same physical GPU. The backend selects a Vulkan device and prefers a discrete GPU that exports external memory. It then scans CUDA devices and matches `VkPhysicalDeviceIDProperties::deviceUUID` against `cuDeviceGetUuid`.

When both UUIDs match, that pair becomes the interop pair and CUDA retains the device primary context that PyTorch uses. With no match, interop stays off and the backend never falls back to device 0, because the wrong GPU corrupts images. Vulkan still renders through CPU staging on hybrid laptops that pick an integrated GPU, on non-NVIDIA hardware, and on software drivers.

### Update Ladder

Interop separates shared memory from cross-queue work order. See [Rendering](../instruments/rendering.md#windows-update-ladder) for the instrument summary.

#### Direct Image Path

The first rung gives CUDA direct write access to the Vulkan image. Each texture allocates an exportable dedicated `VkImage`, imports it into CUDA once, maps it with `cuExternalMemoryGetMappedMipmappedArray`, and binds a surface object. Each update launches one CUDA kernel on the producer stream to read the tensor in place and write the image. No copy occurs, and no Vulkan compute pass runs.

- **Checked-in PTX kernels:** `src/compute/device/cuda/kernels/cmap_direct.ptx` (built from `src/compute/device/cuda/kernels/cmap_direct.cu`) embeds at build time and loads with `cuModuleLoadData`, so builds need no CUDA Toolkit. The kernels compile without fused multiply-add and without fast math to stay byte-exact to `map_f32_to_rgba8`.
- **Accepted tensors:** The direct path accepts a 4-byte-aligned f32 tensor of shape `(H, W)` with a colormap, or a u8 tensor of shape `(H, W, 4)`. The tensor shape must match the texture, and the image format must support CUDA arrays such as RGBA8. The caller checks tensor bounds against the CUDA allocation first so a bad read cannot poison PyTorch's context.
- **Double-buffered image swap:** After a frame samples a texture, the next update writes a second image and swaps them while `ImTextureID` stays stable. One image alone forces the producer stream to wait on the swapchain frame. A texture that no frame sampled yet stays single-buffered.
- **Offscreen canvas exclusion:** The offscreen canvas stays on the buffer path because it composites without frame timeline waits.

`last_device_path()` reports `direct-cmap` or `direct-blit` for this rung. If exportable image creation or CUDA import fails, the backend logs the reason once and uses the buffer path.

#### Buffer Path and CPU Staging

The second rung operates on buffers. Each texture owns a shared `VkBuffer` created with `VkExportMemoryAllocateInfo` and an opaque Win32 handle, imported into CUDA through `cuImportExternalMemory`. The adapter checks the tensor extent and address range. A separate source needs a device copy. The adapter uses `cuMemcpyDtoDAsync` with a non-null stream and `cuMemcpyDtoD` without one. A Vulkan pass then runs a colormap compute shader (`compute`) or `vkCmdCopyBufferToImage` (`blit`).

Because CUDA never touches an optimally tiled image here, the buffer path avoids image tiling and alignment limits. The buffer path needs one Vulkan pass. It skips the VRAM copy when the source already occupies the shared buffer. When no device path applies, or for CPU tensors, the tensor bridge converts on the CPU and uploads once.

#### `alloc_shared` and Imported Allocations

On Vulkan, `alloc_shared` returns a device-backed tensor via `HostRenderer::alloc_device_shared`, which binds the texture shared buffer as a CUDA pointer. Instrument kernels write that memory directly, and the update runs the buffer-to-image pass with zero copies of the data. Without CUDA interop, `alloc_shared` falls back to a CPU vector.

An [imported allocation](../python/zero-copy-tensors.md#imported-allocations) is a memory block exported by the instrument with `cuMemCreate` and a shareable handle. `import_allocation` duplicates the handle, imports it via `VkImportMemoryWin32HandleInfoKHR`, and unwinds cleanly on failure. `update_texture_from_alloc` reads the block at a byte offset with no copy (`compute-imported` or `blit-imported`). The f32 offset must align to `minStorageBufferOffsetAlignment`, and the u8 offset must align to 4 bytes. PyTorch 512-byte sub-allocations satisfy both alignment rules.

Vulkan imports only memory allocated as exportable with a Win32 handle, which excludes `cudaMalloc` allocations from PyTorch's caching allocator. Vulkan exports the buffer and CUDA imports it. The direct path reads compatible f32 colormaps or u8 RGBA tensors in place after checks on shape, stride and address. `ExportablePool` provides opt-in exportable allocations for instruments. DLPack (`CaliperTensor` plus `CaliperTensor.stream`) brings framework interoperability across JAX, CuPy, and MLX, but does not make caching-allocator memory exportable.

### Synchronization and Shaders

Producer CUDA work and Vulkan rendering run on separate queues, so the backend orders them on the GPU. In pipelined mode, each participating texture owns a shared timeline semaphore (`VK_KHR_timeline_semaphore` exported as an opaque Win32 handle and imported via `cuImportExternalSemaphore`). On the buffer path, the CUDA copy signals `base+1`, the Vulkan pass waits on `base+1` and signals `base+2`, and the frame submission waits on `base+2`. On the direct path, CUDA signals the value that the frame waits on. A second frame-signaled timeline stops a kernel from a write to an image still sampled by a frame.

On the buffer path, `retire()` still waits on the frame thread if one texture updates before its previous command buffer finishes. The direct path removes that wait completely. When a producer passes a non-NULL stream, the copy and signal run on that stream and the adapter skips its full-device drain. If a device lacks `timelineSemaphore` or Win32 external semaphores, the backend falls back to synchronous mode (`cuCtxSynchronize` and a fence-waited Vulkan submit). Synchronous mode disables the direct path and reports no stream-ordered handoff.

An in-tree `glslang` compiles `colormap.comp` to SPIR-V through `caliper_compile_shader` in `CMakeLists.txt`. Other built-in shaders use the WGSL generation tools. At run time, `src/compute/wgsl/` wraps pinned Naga 31.0.1 behind `src/compute/wgsl/include/caliper/wgsl.h`. `caliper_wgsl_module_create()` validates WGSL, `caliper_wgsl_module_binding()` and `caliper_wgsl_module_entry_point()` reflect metadata, and `caliper_wgsl_translate_msl()` or `caliper_wgsl_translate_spirv()` translate entry points with bounded errors and panic isolation. Callers free owned outputs with `caliper_wgsl_buffer_free()`, `caliper_wgsl_error_free()`, and `caliper_wgsl_module_destroy()`. CMake exposes the library as `caliper::wgsl` via `CALIPER_WGSL_LIBRARY`, `CALIPER_WGSL_DOWNLOAD`, or `CALIPER_WGSL_FROM_SOURCE` (see [Setup and Build](setup-and-build.md#cmake-presets-and-options)).

### Log Lines and Environment Switches

The Vulkan backend prints one-time lines tagged `[vulkan] device path:` to stderr so every run reports its active path.

<!-- by hand: The log lines come from calls in the interop paths. No declaration maps them to diagnoses. -->
| Log Line | Meaning |
|---|---|
| `sync mode: pipelined (shared timeline semaphores)` | Interop paired and timeline semaphores active |
| `sync mode: synchronous (timeline semaphores unavailable)` | Interop paired without GPU pipelining |
| `CUDA interop OK — zero-copy (kernel reads the tensor, writes the image)` | Direct image path active |
| `CUDA interop OK — GPU-resident (no CPU staging)` | Buffer path active with one VRAM copy |
| `CUDA interop OK — zero-copy (alloc_shared in place)` | In-place `alloc_shared` update active |
| `import path OK — zero-copy (imported allocation in place)` | Imported allocation path active |
| `direct image: ... using the buffer path` | Direct setup failed for a texture |
| `external-memory interop unavailable`, `tensor not CUDA-resident` | CPU staging fallback active |

Two environment variables control Vulkan runtime behavior and telemetry:

- `CALIPER_VULKAN_NO_DIRECT` disables direct CUDA writes to an image. Other paths include a shared buffer, an imported allocation and CPU staging.
- `CALIPER_VULKAN_STATS`: Any value records frame intervals and update stalls and prints `[vulkan] stats: N frames, ms p50 .. p99 .. max ..; updates direct .. buffer ..; kernel waits on a frame ..; retire blocks .. (.. ms total)` at exit.

Caliper has no fallback renderer. When Metal on macOS or Vulkan on Windows cannot start, the app prints the backend failure reason and exits with status 1 (see [Rendering](../instruments/rendering.md#no-fallback-renderer)). On WebGPU in Caliper Web (`src/runtime/renderer/webgpu_renderer.cpp`), Caliper destroys released textures once their last submit completes. It also releases texture views at frame end after ImGui drops bind groups and pools released point buffers by power-of-two capacity.

## Linux Vulkan and CUDA Interoperability

On Linux, `src/runtime/renderer/platform/vulkan_ui_textures_linux.cpp` gives tensor updates to `src/runtime/renderer/vulkan_tensors.cpp`. The latter contains no OS code. Three parts support that file:

- **Shared Vulkan objects:** `src/compute/gfx/vulkan_share.cpp` makes the images, buffers and timeline semaphores that CUDA imports, and it imports the allocations that CUDA exports. `src/compute/gfx/platform/vulkan_handle.h` is the only part that knows the type of the OS handle.
- **CUDA side:** `src/compute/device/cuda/cuda_interop.cpp` imports the objects and launches the kernels. `src/compute/device/cuda/platform/interop_linux.cpp` passes the file descriptors to the driver.
- **Graphics layer:** The Vulkan backend takes a shared buffer as a native buffer, and a frame can wait for a value of a timeline semaphore.

### Direct Images

A CUDA kernel reads the tensor in place and writes an `RGBA8` image in memory of its own. The kernels of `cmap_direct.ptx` map `f32` values and copy `u8` pixels with four channels. The kernel of `src/compute/device/cuda/kernels/expand_u8.cu` expands `u8` pixels with one to three channels. The renderer first checks the shape, the strides, the alignment and the range of the tensor, because a bad read stops the CUDA context of the model.

CUDA waits for each stream of its context when it loads a kernel. Thus the kernels load when the first renderer of a process pairs with the device, and each later renderer takes the same kernels. If the model already works, the start of the first renderer waits for it. No texture and no frame waits for this load.

Each texture has at most two such images beside the texture of the graphics layer. When a frame drew the front image after its last write, the next update writes the other image and brings it to the front. The `ImTextureID` stays the same, and the draw replaces it with the descriptor of the front image. A CPU upload or an imported update brings the texture of the graphics layer to the front again.

### Graph Captures of the Model

`torch.cuda.graph` captures in the CUDA mode global by default. In this mode, CUDA refuses each call of another thread that it counts as unsafe, and the capture of the model is then invalid. Each import and each release of a shared object is such a call. The CUDA side sets its thread to the mode relaxed for these calls and then restores the mode of the thread. The Windows adapter does not set this mode.

A question for the end of an event and the unload of a kernel are such calls too. The threads of Caliper Py and Caliper C++ that make them first set their own mode to relaxed, through the function `permit_captures` of the device adapter. These are the threads that publish snapshots, send them over the network, remove programs and call a details function. The thread of the script keeps its mode.

The other calls of an update need no mode, because PyTorch captures on a non-blocking stream. A producer that captures on a blocking stream must give its tensors a stream of their own. Without one, an update runs on the default stream of CUDA. CUDA orders this stream with each blocking stream, and it ends the capture.

### Event Order

Each texture has one timeline semaphore, and the renderer has one for its frames. An update adds these steps to the stream of the producer, and the frame thread waits for none of them:

1. Wait for the last value of the texture.
2. Wait for the last frame that drew the target image, if that frame did not finish.
3. Run the kernel.
4. Signal the next value of the texture.

On Linux, `vulkan_frame_submission_linux.cpp` submits the waits for the next frame. The GPU waits for the last value of each image in that frame. For an imported allocation with a stream, the stream signals the value and the Vulkan program waits for it. The objects of a released texture stay in use until its last value and its last frame are complete.

If the stream of a texture stops before its signal, the frames that draw this texture do not finish. The Windows path has the same property.

### Pages of the Font Atlas

Dear ImGui asks its renderer for each page of the font atlas and for each new glyph. On Linux, `VulkanUiTextures` uploads each page through the graphics layer of its owner. The upload has a submission of its own, and the frame that draws the glyph follows it on the same queue. Thus no upload waits on the CPU.

The Vulkan backend of Dear ImGui waits for the whole queue after each upload. This queue can hold an update that waits for the model. Thus the renderer gives that backend no texture request. Each other renderer with Vulkan still uses the uploads of that backend.

### Memory of Released Textures

CUDA waits for each stream of its context when it frees a shared event, image or buffer, and the model cannot start new work in this time. Thus the renderer does not free the objects of a released texture at once. The next texture of the same width and height takes them, with a new descriptor. An instrument that makes a texture of the same size for each result never waits at a release.

Two rules bound the memory of the unused objects:

- **Highest use:** the textures in use and the unused objects together keep at most the memory that the textures needed at one time. When a texture gets a new image or shared memory and the sum is above this value, the renderer frees the oldest unused objects.
- **Failed allocation:** when Vulkan or CUDA cannot allocate a shared object, the renderer frees all unused objects and tries once more. The CUDA allocator of PyTorch does the same with its cached blocks.

Under each rule, the release waits for the queued work of the model. An instrument that changes the size of its textures can meet this wait. An update of a texture that already has its two images never does.

### Frames of an Instrument Process on Linux

A C++ library instrument draws in the process `caliper-instrument-host` ([Processes](data-flow-and-threads.md#processes)). Its canvas renderer draws each frame directly into an image that the app shares, thus the frame uses device tensors in the same way as a frame of the app. It draws the front image of each texture, waits on the GPU for the last value of the texture, and signals its own end. The process tells the app that the image is ready only after the GPU ended the frame. Thus the app needs no wait for the instrument.

### Linux Device Tests

`caliper_gfx_tests` covers these paths on a Linux machine with a desktop session and an NVIDIA GPU. The cases `gfx/Vulkan+CUDA*` compare the pixels with the CPU reference. The cases `gfx/Linux tensors*` need a build with `-DCALIPER_TEST_VULKAN_CUDA=ON` and the CUDA toolkit. They hold a stream, check that no call waits for it, and check that the copy counters stay at zero.

`caliper_gfx_vulkan_tests` covers the shared objects alone. It fails on each message of the validation layer. The graphics suite runs without the layer. [Pixel-Exact Graphics Suite](testing.md#pixel-exact-graphics-suite) gives the manual run with it.

### Messages of the Validation Layer

The Khronos validation layer (version 1.4.328.1) reports three messages for correct uses of shared objects on Linux. Test programs showed the cause of each one. They ran the same work twice and changed only the facts that the layer can see. The product code contains no change for these messages, and no tool filters them.

- **`VUID-VkMemoryAllocateInfo-allocationSize-01742`:** Each import gets a duplicate of the file descriptor, because the driver takes the descriptor of a successful import and closes it. The duplicate can get the number of a descriptor that Vulkan exported before and that the process closed. The layer then compares the import with its record of the old export. With a duplicate at an unused number, the same import gave no message, and Vulkan read the correct values in both runs.
- **`SYNC-HAZARD-READ-AFTER-WRITE`:** The layer does not track the signals of a semaphore after its export. It then finds no order between the layout change of an image and a copy that waits for the signal of this change. With the same two submissions and a semaphore without an export, it gave no message.
- **`VUID-VkSubmitInfo-pSignalSemaphores-03242`:** The layer compares the value of a signal with the counter when it retires the submission. If the CPU waited for a later value of CUDA before that, the counter is already higher. When the CPU also waited for the first value, the same signals gave no message. In a run of the whole suite, the layer can report the same text with the name `UNASSIGNED-CoreChecks-unhandled-submit-error`.

[](){#windows-verification}
## Windows Hardware Verification

Run this checklist on a Windows machine with an NVIDIA GPU after changes to Vulkan, CUDA, or torch adapters. Specifically, test edits to `src/runtime/renderer/platform/vulkan_renderer_win.cpp`, `src/runtime/tensor_bridge/tensor_bridge.cpp`, and CUDA kernels because macOS excludes those paths.

```mermaid
flowchart LR
    build[Build] -->|binaries| test[Run Tests]
    test -->|no skips| run[Run Instrument]
    run -->|log lines| record[Record Results]
```

### Hardware Requirements

Verify the test machine before you configure:

- **NVIDIA GPU and current driver:** The driver supplies `vulkan-1.dll` and `nvcuda.dll`.
- **Interactive desktop session:** Hidden Vulkan test windows fail inside some remote desktop sessions and cause skips.
- **Build tools:** Visual Studio 2022 (MSVC x64 developer command prompt), CMake 3.25 or later, Ninja, and Git.
- **CUDA Toolkit for torch CUDA tests:** CUDA 12.4 or newer selects `cu124`, 12.1 to 12.3 select `cu121`, and 11.8 to 12.0 select `cu118`. Without a toolkit, CMake selects CPU LibTorch.
- **Single visible NVIDIA GPU:** On a hybrid laptop, assign Caliper to the high-performance GPU in Windows graphics settings so Vulkan pairs with CUDA.

### Build and Test Checklist

Initialize submodules once with `./init-submodules.sh` in Git Bash or `init-submodules.bat` in Command Prompt. Then configure and build with `CALIPER_BUILD_INSTRUMENTS=ON` to compile `examples/hello_world` and `examples/mnist` inside the core build.

<!-- recipe -->
```bat
init-submodules.bat
cmake --preset release -DCALIPER_BUILD_INSTRUMENTS=ON
cmake --build --preset release
ctest --preset release --output-on-failure
ctest --preset release -L gfx --output-on-failure
```

<!-- by hand: The rows summarize test coverage and hardware requirements that the test names do not declare. -->
| Test Rows | Coverage | Requirement |
|---|---|---|
| `gfx/Vulkan` | CPU-staged matrix on Vulkan, byte-exact to CPU reference | Any Vulkan driver |
| `gfx/Vulkan+CUDA` | Direct kernels, buffer compute, mixed paths, bounds refusal, semaphore bursts, `alloc_shared`, imports, and timing | One UUID-paired CUDA GPU |

Iterate on device rows with `caliper_gfx_tests -tc="gfx/Vulkan+CUDA*"`. The binary prints `[caliper-tests] skipped N of M test cases ...` for skips. It exits with code 77 if a GPU is unavailable and no test fails. With `CALIPER_REQUIRE_GPU=1`, a skip such as `no Vulkan ICD` or `no CUDA interop / not single-GPU` fails the run ([Environment Variables](testing.md#environment-variables)). A byte-exact comparison against `map_f32_to_rgba8` falls under No looser checks in [Test Rules](testing.md#test-rules).

### Runtime Logs, Stats, and Validation

Launch `.\cmake-build-release\caliper.exe` from a terminal to inspect stderr. Open `MNIST Example` (`ai.caliperapp.mnist`) and start training in the window. Confirm `[renderer] vulkan`, the `sync mode: pipelined` line, and the expected `CUDA interop OK` or `import path OK` lines.

Compare two configurations of the same binary with `CALIPER_VULKAN_STATS=1`: default (direct path) and `CALIPER_VULKAN_NO_DIRECT=1` (buffer path). Alternate runs to isolate laptop thermal limits and compare against [Vulkan and CUDA Costs](#vulkan-and-cuda-costs). After descriptor, pipeline, or parameter-block changes, install the Khronos Vulkan validation layers separately and run once with `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation`.

Record the commit SHA, preset, tree cleanliness, GPU model, driver version, Windows version, CUDA toolkit version, and LibTorch variant. Also record CTest counts, skip summaries, `[renderer]` and `[vulkan]` log lines, `CALIPER_VULKAN_STATS` lines, and any unrun configurations.

[](){#live-session-layout}
## Live Shared-Memory Session Layout

A local live session connects a producer and a viewer on one computer through POSIX shared memory and a local socket. The producer runs Caliper Py or Caliper C++ on macOS or Linux. The control segment holds metadata, and each view has a segment for its tensors. On macOS, Metal wraps the mapped data pages in a shared `MTLBuffer` with `newBufferWithBytesNoCopy` for zero-copy reads.

```mermaid
flowchart TB
    file[("Session File")] -->|lists| socket(Session Socket)
    socket -->|descriptor| ctl[("Control Table")]
    socket -->|descriptor on request| view[("View Segment")]
    ctl -->|up to 64 rows| row[View Row]
    view -->|first page| head[Header Page]
    head -->|then 3 slots, 1 for a series| slot[Slot]
    slot -->|holds| pay[Payload]
    slot -->|optional| aux[Aux Region]
    slot -->|256 bytes| stats[Stats Region]
```

### Session Files

The client keeps the files of its session in `<data_root>/live/`. The root resolves from client `data_dir` first, then `CALIPER_DATA_DIR`, and finally the Caliper App data directory (`~/Library/Application Support/Caliper` on macOS, or the Caliper C++ view part `data_dir`). Each name contains the token, with a `+` and the lowercase letter for each capital letter. Thus two tokens have different files on a disk that ignores case.

<!-- by hand: the code builds the file names, and no declaration states the content of each file -->
| File | Content |
|---|---|
| `session-<token>.lock` | Nothing. The lock on this file is the ownership of the token |
| `session-<token>.sock` | The socket that a viewer connects to, or a link to it |
| `session-<token>.json` | The PID, the start time, the token, the script name, the views and the viewer |

The session list reads the JSON file, and the client writes this file atomically after each change. A client can also write no JSON file. The list then omits the session, but the lock file and the socket still exist, and a viewer can attach to the token. On close, the client removes the files.

### Session Ownership

A lock proves that a producer is alive. A PID does not, because the system can give the PID to another process, and two PID namespaces can share one data folder. The producer takes an exclusive `flock` on the token file before the file gets its name. It holds the lock until it exits, and the kernel releases the lock when the producer dies. A second producer with the same token in the same data folder gets an error while the lock has a holder.

A free lock proves the death of the producer. The next producer with the token, or the next session list, then removes the files of the dead session. Neither of them compares a PID, a time or a heartbeat. The file `<data_root>/live/.lock` orders claims and cleanups. A producer waits for this lock, but the session list does not wait.

A lock belongs to an open file description, and a fork child shares the descriptions of its parent. Thus a fork handler closes the descriptors of the session in each fork child, and `O_CLOEXEC` closes them on `exec`. A new child has the lock until its handler runs. If a kill ends the producer before that, the session counts as alive until the handler closes the lock. A child that some other mechanism creates can keep the lock. Then the session counts as alive until that child exits.

### Shared Memory and Permissions

The segments are page-aligned POSIX shared memory with mode `0600` (same-user access only, as [Live Streaming](../python/live-streaming.md#security) states). They have no name while they hold memory. On Linux, the client opens an unnamed file in `/dev/shm`, and no later call can give it a name. It reserves the space before the first write. On macOS, the client creates a segment with a random name and removes the name before it sets the size. If the client dies between these two calls, an empty name stays, which holds no memory. The kernel frees a segment when the last process that has it exits. As a result, a crash or a kill of the script leaves no shared memory.

The control segment stores a session header and up to 64 view rows guarded by a `generation` seqlock. Each view segment starts with a header page of atomic sync words. Three slots follow that header, or 1 ring slot for a series. Each slot holds a payload, an optional auxiliary region, and a 256-byte stats region. Every shared struct carries `magic`, `version`, and `struct_size`, and an incompatible reader refuses it safely.

Each payload starts on a page boundary. The client aligns the auxiliary and stats regions to 256 bytes. A v3 reader accepts any `float` alignment for these regions if they fit in the segment and do not overlap.

### Session Socket

The producer gives its segments to the viewer as file descriptors over the socket. A thread of the client answers the socket, and thus the training thread never waits for a viewer. The kernel tells both sides the user of the other side, and each side refuses another user.

The viewer connects, and the producer answers with the descriptor of the control segment. The viewer then finds the views in the control table and asks for each view by its id. The client can add a view later. Then the generation changes, and the viewer asks for the new segment. The viewer connects and asks without a wait, and `caliper_core_live_poll` takes the answers. A script in a debugger answers when it runs again.

The open connection is the claim of the viewer, and a session has one viewer. A second viewer gets a refusal with the PID of the first one, also when the first one is slow. The heartbeat in the control table reports only that the viewer wants snapshots. When the connection ends, the client frees the slots of that viewer. A viewer that has a pending GPU read keeps the connection until the read finishes. Thus the producer cannot write into a slot that a kernel still reads.

The end of the connection also tells the viewer about the producer. A client that closes stores `CALIPER_LIVE_SESSION_CLOSED` in the control table before it ends the connection. If the connection ends without this value, the script was lost, for example by a kill. The viewer keeps the segments that it has. The last frames thus stay valid after a close and after a loss.

A socket address holds 103 bytes on macOS and 107 bytes on Linux. For a longer path, the client puts the socket into a private folder in `TMPDIR`, and `session-<token>.sock` is a link to it. Chromium uses this method for its profile folder.

Each segment uses one file descriptor of the producer and one of the viewer. When a process has reached its limit of open files, the call fails with a text that names the limit.

### Protocol Constants and Shared Structs

All constants, enums, flags, and append-only shared structs live in `sdk/c/include/caliper/live.h`.

<!-- c-api ids sdk/c/include/caliper/live.h CALIPER_LIVE_PROTOCOL_VERSION CALIPER_LIVE_*_MAGIC CALIPER_LIVE_MAX_VIEWS CALIPER_LIVE_SLOTS CALIPER_LIVE_NAME_MAX CALIPER_LIVE_SESSION_MAX CALIPER_LIVE_SCRIPT_MAX CALIPER_LIVE_STATS_BYTES CALIPER_LIVE_SLOT_NONE CALIPER_LIVE_ATTACH_WINDOW_NS -->

<!-- c-api types sdk/c/include/caliper/live.h CaliperLiveKind CaliperLiveEntryState CaliperLiveSessionState level=4 -->

Snapshot slot flags occupy the `flags` field of each slot header:

<!-- c-api ids sdk/c/include/caliper/live.h CALIPER_LIVE_SNAP_* -->

The control segment and view segments carry these append-only structs:

<!-- c-api types sdk/c/include/caliper/live.h CaliperLiveControl CaliperLiveViewEntry CaliperLiveSlotMeta CaliperLiveSegmentHeader level=4 -->

### Lock-Free Slot Synchronization

The viewer updates a heartbeat in the control table on each poll. `caliper_live_client_attached` checks that heartbeat, and with no attached viewer the client skips snapshots completely. A GPU snapshot can copy tensor data or compute a result directly in a free slot. For example, a histogram accumulates counts in the slot. CPU tensors and series use separate paths. The viewer samples at its own frame rate.

Publish and claim operations are lock-free through `seq_cst` atomic stores on shared memory. The viewer holds at most two claims per view: `viewer_reading_slot` (the current applied snapshot) and `viewer_prev_slot` (the previous snapshot until its GPU read retires). After a snapshot that the viewer did not adopt, `viewer_prev_slot` can hold the same slot as `viewer_reading_slot`. The client writes only a slot that is not `published_slot`, not claimed, and not in flight. If no slot is free, the client drops the new snapshot and increments `dropped_client`.

After a polled `torch.mps.Event` signals snapshot completion, the client populates slot metadata, stores `published_slot` with `seq_cst`, and increments `seq` with release order. When the viewer sees a new `seq` and holds no previous claim, it stores its current claim in `viewer_prev_slot`. It then loads `published_slot`, stores `viewer_reading_slot` with `seq_cst`, and checks `published_slot` again in a retry loop. `caliper_core_live_view_read_done` polls completion handles without a wait. Because claim words track one reader, each local session supports one viewer.

### Slot Claims

Slot retention duration depends on how each view kind consumes payload memory.

<!-- by hand: The read and release rules depend on the renderer paths. No declaration lists the slot lifetime for each kind. -->
| Kind | Payload Read | Slot Release |
|---|---|---|
| Heatmap, image | Once per apply into the view texture, and by the hover while the view shows it | When the view adopts a later snapshot and the device update of the apply that read the slot has finished |
| Points | Redrawn on GPU on payload, camera, or resize change | Current slot stays claimed and previous slot releases after its last frame retires |
| Series | Append-only single ring slot copied for the visible window | Never claimed |
| Histogram | Bin counts copied at apply | Immediate |

[](){#versions}
### Protocol Versions and Threading

The live shared-memory protocol is version 3 in `sdk/c/include/caliper/live.h`, and embed typed views are version 1.3 in `sdk/c/include/caliper/live_views.h`. Within a version, shared structs are append-only, and readers reject mismatched magic, mismatched protocol version, or smaller `struct_size`. Dtype codes match `CaliperDType` in `sdk/instrument/include/caliper/tensor.h`.

The session client and reader share one POSIX implementation on macOS and Linux.
The client adds the row of a view to the control table after it has made the segment.
The Linux client gives callers the CPU address through `host_ptr`.
On macOS, each Metal buffer keeps its mapping until the last reference to the buffer ends.

The Linux CUDA reader checks both pageable memory attributes on the device of the active stream.
The kernel reads the payload, optional point labels and published statistics at their addresses in the reader mapping.
The file size, view shape and segment header bound each region.
A series uses one unclaimed slot and stays on the CPU.

The reader records an event after the last read on that stream.
Each pending read shares the connection with its source.
The claim, the view mapping and the connection stay valid through completion, even after detach, view replacement or producer exit.
If an event fails, the reader tries to drain the stream.
If the drain also fails, it keeps the claim, the mappings and the connection until process exit.

Client calls run from one thread at a time per client and serialize under the Python GIL. `caliper_live_client_attached` and session list functions are thread-safe. Viewer calls (`caliper_core_live_*`) run on the frame thread only.

<!-- by hand: This selection groups the components of one data path across several modules. -->
| Component | Identifier | Source |
|---|---|---|
| Snapshot Ring | `SnapshotRing` | `sdk/python/caliper/_ring.py` |
| Session Transport | `SessionTransport` | `sdk/python/caliper/live.py` |
| Window Transport | `WindowTransport` | `sdk/python/caliper/_inproc.py` |
| Session Reader | `ShmSource` | `src/compute/live/live_run.cpp`, `src/compute/live/shared_source.cpp` |
| Viewer Core | `live_core` | `src/runtime/live/live_core.cpp` |
| Hosted Viewer | Hosted Caliper C++ view part | `src/runtime/live/live_attach.h` |
| Caliper C++ | `caliper_core_live_apply()` | `sdk/c/include/caliper/live_views.h` |

## Performance and Memory Budgets

This section summarizes measured host, Python, and GPU costs alongside the explicit memory budgets for DuckDB stores and interpretability workloads.

`src/protocol/base/machine_budget.h` declares the inputs of the memory probes, and Caliper Py uses the same inputs. On macOS the system reports physical RAM through `hw.memsize`. On Linux only the `0::` record identifies the unified cgroup hierarchy. The native reader and Caliper Py accept unsigned 64-bit byte counts. A count of zero is valid. An invalid amount supplies no limit.

[](){#python-calls}
### Host and Python Call Cost

With no viewer attached, 100,000 calls per benchmark row (`tools/bench/bench_call_cost.py` on Apple Silicon with MPS tensors) measure sub-microsecond cost for view calls. Scene calls cost a few microseconds because they validate host metadata only. `caliper.histogram` bins with `index_add_` rather than `torch.histc`, because `torch.histc` on MPS triggers a 15 to 53 ms queue drain.

<!-- by hand: The costs are benchmark results. No declaration supplies these measurements. -->
| Call or Path | Median Cost | Tail or Notes |
|---|---|---|
| `caliper.step()` (empty queue) | 22 ns | Counts the step only |
| `caliper.series(1.0)` (no viewer) | 0.125 µs | p99 0.209 µs |
| `caliper.show` (no viewer) | 0.167 µs | p99 0.291 to 0.292 µs |
| `scene.mesh`, `scene.lines`, `scene.points` (no viewer) | 2.33 to 2.83 µs | p99 3.08 to 3.63 µs, host metadata checks only |
| `caliper.show` with MPS snapshot (256² to 2048²) | 35 to 57 µs | Flat with size, skipped call 1.7 to 2.2 µs |
| Hub relay (512 × 512 heatmap, 60 Hz, 4 viewers) | 1.4 ms | p99 below 3 ms at 240 MiB/s (`caliper_hub_tests`) |
| Native 1024² f32 embed view (`WAIT_GPU` vs CPU) | 0.174 ms vs 0.680 ms | 2048² is 0.270 ms Metal vs 2.991 ms CPU staging |

[](){#live-streaming-overhead}
### Live Streaming

Benchmarks in `tools/bench/` (M5 Max, 18 cores, 64 GB RAM, `TinyCNN` plus an in-place f32 weight) compare live streaming against a commit-matched control. Because `torch.mps.Event.record()` commits PyTorch's command buffer early, a plain baseline without events understates baseline throughput by 40 to 75 percent. Against the commit-matched control at 60 Hz, Caliper keeps 98.3 to 99.5 percent throughput in own-window mode and 98.1 to 99.4 percent in attach mode. Median step-to-screen latency is 19 to 40 ms (mostly PyTorch queue depth) with 0.000 MB extra `torch.mps.current_allocated_memory()`.

`tools/bench/probe_foreign_mtlbuffer.py` verified foreign `MTLBuffer` import via `torch.from_dlpack` (`kDLMetal`). A 1024 × 1024 snapshot costs 0.057 ms on CPU compared with 3.6 ms for a synchronous drain. On Caliper API (`src/app/api/api_server.h`, `src/app/api/app_api.h`, `src/app/builder/app_session.h`, `src/app/api/session_gateway.h`), one hub thread answers requests without waits on the app. The frame thread drains commands, and a worker thread encodes PNG captures. On persistent `caliper.data.v1` stores, repeated `CREATE OR REPLACE TABLE` calls grow the write-ahead log and slow rebuilds from 80 ms to 500 ms. Use `TEMP` tables for transient updates instead, and see [View Calls](../python/view-calls.md#call-cost) for user call budgets.

### Vulkan and CUDA Costs

Measured on an RTX 500 Ada laptop GPU (driver 596.47, Release build):

- **Direct versus buffer path:** On `MNIST Example` (`ai.caliperapp.mnist`, 20 s per run), training throughput stays flat across both paths. The direct path removes 2.5 to 3.5 s frame-thread stalls in `retire()`. Frame time p99 drops from 19.8–22.5 ms to 12.8–19.3 ms, while p50 stays at 8.3 ms under vsync.
- **Double buffering:** One image per texture forces about 97 percent of kernels to wait on a frame. Thirty-second training then drops from 1,407 steps to 880–897 steps.
- **Update cost by size (call / done):** `256 × 256` takes 57 / 265 µs on buffer and 30 / 65 µs on direct. `4096 × 4096` takes 100 / 1971 µs on buffer and 51 / 1391 µs on direct (`sdk/instrument/tests/test_torch_adapter.cpp` and `gfx/Vulkan+CUDA`).
- **Texture lifecycle:** Texture create and release cost about 1 ms at instrument sizes, and release waits for queue idle.

### DuckDB Sizing

DuckDB defaults to all hardware threads and 80 percent of physical RAM per database instance. Because Caliper App opens three stores (`metrics`, `artifacts`, and `data`) beside UI rendering, jobs, and ML workloads, `src/core/stores/duckdb_sizing.h` computes bounded defaults.
The three stores use `src/core/stores/duckdb_config.h` to set both limits in `DBConfig`.
They share `duckdb_apply_resolved_limits` in `src/core/stores/duckdb_sizing.h` with the workspace loader.
If DuckDB rejects a memory limit from the environment, this function reports the error and applies the default for that store.

<!-- BEGIN generated native_tables store limits -->
| Store | RAM Share | Memory Range (Decimal MB/GB) | Thread Share | Thread Range |
|---|---|---|---|---|
| `metrics` | 2% of RAM | 512 MB to 4 GB | `cores / 4` | 1 to 4 |
| `artifacts` | 1% of RAM | 256 MB to 2 GB | `cores / 16` | 1 to 2 |
| `data` | 25% of RAM | 2 GB to 32 GB | `cores / 2` | 2 to 16 |
<!-- END generated native_tables store limits -->

If physical RAM cannot be read, the memory floor applies. Global overrides `CALIPER_DUCKDB_THREADS` (integer 1 to 1024) and `CALIPER_DUCKDB_MEMORY_LIMIT` (DuckDB size string such as `4GB`) apply to all three stores. Per-store variables (`CALIPER_DUCKDB_METRICS_*`, `CALIPER_DUCKDB_DATA_*`, and `CALIPER_DUCKDB_ARTIFACTS_*` with `_THREADS` or `_MEMORY_LIMIT`) win over the global variables. An invalid thread value logs one line to stderr and falls back to the computed default.

### Interpretability Memory Budgets

TransformerLens, SAE, and circuit-tracing workloads use `MemoryGuard` in `sdk/python/caliper/interp/_memory.py`. On MPS, the default limit is Metal's recommended working set. `MemoryGuard` sets the Torch memory fraction to the limit divided by the working set, with a maximum of one. On discrete CUDA, the default device limit is total device memory. The separate host limit defaults to 80 percent of physical RAM. The CPU limit uses the same RAM share.

On Linux, a request for `cuda` uses the current Torch device for the shared pool decision. If that device is integrated, the guard keeps it for all checks. For other devices and on Windows, Torch resolves `cuda` at each check. An explicit device index stays fixed on both platforms.

The native adapter reports access through host page tables and shared physical memory separately. The first property permits shared slots. The second determines the memory budget. For an integrated device, `MemoryGuard` uses one limit of 80 percent of physical RAM after the cgroup v2 `memory.max` cap. An explicit `limit_gb` takes precedence over `CALIPER_INTERP_MEMORY_BUDGET`, which takes precedence over the default. Caliper App derives the same limit in `src/protocol/base/machine_budget.h`. `MachineBudget::shared_limit_bytes` holds it for an integrated device, and `shared_headroom_bytes` gives the room that stays after resident memory and CUDA reservations. That room is never more than `MemAvailable` or the room in a cgroup. A cgroup limit of zero is a capacity of zero.

The shared pool estimate adds process RSS and the device bytes that the standard Torch allocator reserves. RSS already includes resident shared mappings. A reservation compares only the requested increase with Linux `MemAvailable` and the space left under each visible cgroup limit. Each finite limit and its `memory.current` give the available space for that cgroup. A zero limit or zero available space prevents any increase. If a measurement is unavailable, the other limits still apply.

By default, each call to `MemoryGuard.check()` measures memory. With `force=False`, the guard can reuse a measurement for 15 seconds. The guard writes JSON telemetry to stderr. On macOS, it reads the process footprint. A budget excess raises `CleanStop`.

`BudgetMemory` wraps an active `MemoryGuard` with a tighter scoped cap for sub-tasks, and `StopControl` converts `SIGINT` and `SIGTERM` into boundary `CleanStop` exits. On macOS MPS, `autorelease_scope()` and `buffer_batch_pool_scope()` push and pop Objective-C autorelease pools (`objc_autoreleasePoolPush` and `objc_autoreleasePoolPop`) around batch attribution calls. Temporary Metal objects thus drain promptly after each batch instead of growth across batches.

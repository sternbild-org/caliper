---
kind: concept
---

# Native Modules

The [Linux wheel](../development/setup-and-build.md#linux-training-build) includes three native extensions. `caliper._netio` sends network streams, `caliper._live` manages local sessions, and `caliper._producer` runs GPU programs. The macOS wheel also includes `caliper._native` for windows and offscreen views. Each extension loads when a script uses its feature.

```mermaid
flowchart TB
    pkg["Caliper Py"]
    pkg -->|window, offscreen| native["caliper._native"]
    pkg -->|local live session| live["caliper._live"]
    pkg -->|serve, connect| netio["caliper._netio"]
    pkg -->|GPU programs| prod["caliper._producer"]
    native --> embed["Caliper C++ View Part C Interface"]
    live --> shm["POSIX Shared Memory"]
    netio --> ws["Caliper Net WebSocket"]
    prod --> wgsl["caliper-wgsl and CUDA or Metal"]
```

Each native extension isolates one runtime subsystem behind a narrow nanobind boundary so importing `caliper` stays fast and never pulls in AppKit, GLFW, Metal, or PyTorch prematurely.

## Extension Overview

<!-- by hand: The nanobind_add_module() calls in sdk/python/CMakeLists.txt, sdk/python/netio/module.cmake and src/runtime/embed/python.cmake select the sources. -->
| Module | Source File | Primary Role | Load Trigger |
|---|---|---|---|
| `caliper._native` | `sdk/python/src/_native.mm` | In-process `libcaliper` core, window, offscreen canvas, and Metal rendering | `caliper.window()`, `caliper.offscreen()`, or native constants |
| `caliper._live` | `sdk/python/src/_live.cpp` | POSIX shared-memory live session client, DLPack slots, and discovery | First view call (default) or `caliper.session()` |
| `caliper._netio` | `sdk/python/src/_netio.cpp` | GIL-free WebSocket server and hub client for the Caliper Net wire protocol | `caliper.serve()` or `caliper.connect()` |
| `caliper._producer` | `sdk/python/src/_producer.mm, sdk/python/src/_producer.cpp` | Headless WGSL compute for programs, pieces, and operators | First GPU program or piece sent to a watched run |

The `_producer` module uses the Objective-C++ source on macOS and the C++ source on Linux.

## Caliper C++ View Part Core

`caliper._native` binds the Caliper C++ view part C interface (`caliper/embed.h`) and typed live views (`caliper/live_views.h`). It exposes `Core`, `SharedBuffer`, `colormap_lut` and `monotonic_ns` to `sdk/python/caliper/_inproc.py`. One process owns at most one `Core` instance, as the Caliper C++ view part contract requires.

In `caliper.window()` mode, `_native` creates a GLFW window, hands its `NSView` to `attach_canvas`, and starts a dedicated C++ render thread. The main thread attaches the canvas before the render thread starts. The render thread handles frames while GLFW collects input on the main thread. Each snapshot slot is a `SharedBuffer` backed by a Caliper-allocated shared `MTLBuffer` exported through DLPack (`kDLMetal` for MPS, `kDLCPU` for CPU). Shared pointers keep the device segments alive until the render thread applies the snapshot. The thread can release them without the GIL.

In `caliper.offscreen()` mode, the same render loop waits for requests because the script controls each draw. The caller waits for the update and any frame due before it reads the result.

## Shared-Memory Client

`caliper._live` binds the client side of the local live-session protocol (`caliper/live.h`) and backs `sdk/python/caliper/live.py`. The Linux wheel builds this module from the POSIX client. The macOS module gets the device of a framework buffer from the Metal adapter. It exports `Client`, `Segment`, `list_sessions`, `data_root`, `now_ns`, `registry_id_of_buffer`, `_device_capabilities`, `_device_memory`, `_device_permit_captures`, and `_pin_failed_stream_work`. The local session queries `_device_capabilities` for `stream_ordered` and `shared_segments` to accept a CUDA device. Thus this route does not need `caliper._netio`.

`Client` creates the control shared-memory segment and the socket of the session, and it writes a JSON record in `live/` with mode `0600`. Its `attached()` method reads the viewer heartbeat with one atomic load so unattached view calls return immediately. `Segment` maps one view's shared-memory segment (3 slots, or 1 for a series) and returns DLPack capsules over the segment's shared `MTLBuffer` or POSIX mapping (CPU and supported Linux CUDA devices).

Each capsule retains a reference to its `CaliperLiveSegment` inside its DLPack deleter. As a result, a PyTorch tensor created with `torch.from_dlpack` keeps the shared mapping and `MTLBuffer` valid until PyTorch frees its last storage alias, even after `remove()` or `close()`. The publisher retains CUDA slots and their inputs until the writer stream completes. `list_sessions()` scans `live/` and removes the files of scripts that ended without a close.

## Network I/O Engine

`caliper._netio` implements the GIL-free sender and receiver for the Caliper Net wire protocol behind `caliper.serve()` and `caliper.connect()`. It exports `Server` to `sdk/python/caliper/_net_native.py` and the device registry helpers (`_device_capabilities`, `_device_memory`, and `_device_permit_captures`). One C++ network thread handles TCP connections, HTTP static assets, WebSocket upgrades, handshakes, and ping timers. The same thread runs latest-wins snapshot queues, coalesced series deltas, binary frames, and outbound hub connections (`connect_upstream()`).

The native sender frames data outside Python to avoid GIL contention with the training loop. The Python training thread reduces due snapshots on their MPS or CUDA device and queues non-blocking copies to pinned host buffers. The pump thread waits in `Server.control()` with the GIL released. It polls the `query()` method of the `torch.mps.Event` or `torch.cuda.Event` of each pending copy and passes completed bytes to `_copy_snapshot()` and `_publish_snapshot()`, or to `series_append()`.

When it creates a sender without `caliper._netio`, `caliper.serve()` uses the Python `websockets` transport in `sdk/python/caliper/_net.py` and prints one notice to standard error. `CALIPER_NETIO=0` selects that transport without the notice for a new sender. If a hub connection already has a native sender, `serve()` reuses it. `caliper.connect()` requires `_netio` and raises `RuntimeError` when the native module is absent.

## GPU Derive Runtime

`sdk/python/caliper/_programs.py` loads `caliper._producer` on demand. Both platforms use `sdk/python/src/_producer_binding.inc` to call the runtime in `src/compute/producer/`. The platform bindings retain DLPack capsules. The adapter checks each tensor and its byte range. Scripts that only stream ordinary views do not need this module.

For a tensor on an accelerator, Caliper Py reads the device registry through `caliper._netio` or `caliper._live`.
If neither module loads, the program reports `program.unavailable` with both import errors.
If `caliper._producer` also fails to load, its import error takes precedence.
The producer can identify unsupported CPU storage without the registry.

On macOS, `Runtime` opens a Metal queue on the device of the first bound tensor. On Linux, the model thread runs CUDA kernels in the CUDA context of PyTorch, on a stream of the producer. Each program pass updates the model thread to its current thread while the runtime and its programs stay intact. Cleanup skips the device wait for retired output pages while a different live model thread exists, because that wait ends a graph capture. Both backends use `caliper-wgsl` to translate shaders, and Linux compiles the result with NVRTC. WGSL validation, the binder, and the graphics layer each enforce read-only access to input tensors.

A Linux program reads a contiguous tensor of any PyTorch allocator. [Linux CUDA Inputs](../agents/gpu-programs.md#linux-cuda-inputs) gives the tensors that the producer refuses.

`_producer` imports PyTorch tensors in place from DLPack capsules without a copy of the bytes. It executes due GPU programs on its command queue, both one-pass programs and piece derive passes. It returns one-pass outputs as DLPack capsules over runtime-owned buffers, and it copies published piece resources as bytes. Any sandbox violation or runtime error raises `ProducerError` with a structured error code, source location, and message so the panel displays the refusal without crashing the training script. Build options for all four native modules live in [Setup and Build](../development/setup-and-build.md).

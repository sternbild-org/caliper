---
kind: concept
---

# Live Sessions

A view call does not wait for the GPU, apart from synchronous offscreen output and the cases in [Non-Blocking Training](network-streaming.md#non-blocking-training). When no route is open, the first view call can open a local session. Each route decides whether to take a snapshot.

```mermaid
flowchart TB
    call(["caliper.show(t)"]) -->|tensor| ring["Snapshot Ring"]
    ring -->|local session| sess["Session Transport"]
    ring -->|own window| win["Window Transport"]
    ring -->|network stream| net["Network Sender"]
    sess -->|slot copy| shm[("Shared Memory")]
    win -->|completed snapshot| render["Render Thread"]
    net -->|WebSocket| hub["Hub or Caliper Web"]
    shm -->|reads| viewer["Caliper App or Caliper Viewer"]
    viewer -.->|heartbeat| shm
    viewer -->|apply| embed["Caliper C++ View Part"]
    render -->|apply| embed
```

A snapshot travels from a view call to the Caliper C++ view part through shared memory, an in-process render thread, or a loopback WebSocket stream.

<video autoplay muted loop playsinline width="1600" height="900" style="width: 100%; height: auto;" poster="../../assets/animations/snapshot-ring.png" aria-label="Measured data flow across Python training, POSIX shared memory, and Caliper Viewer in the MNIST example">
  <source src="../../assets/animations/snapshot-ring.webm" type="video/webm">
  <source src="../../assets/animations/snapshot-ring.mp4" type="video/mp4">
</video>

The animation replays 85 ms of `python -m caliper.examples.mnist --mode attach` on an Apple M5 Max at 1/200 speed. A headless Caliper Viewer attaches to the live session and writes heartbeats to the control segment. The recorder (`docs/assets/animations/snapshot-ring/record.py`) logs each `caliper.show` call on `conv1.filters`, each GPU copy, each publish, and each viewer read. Bronze highlights producer work and slot writes, while teal marks a viewer-claimed slot and the active viewer frame. Inside the 85 ms window across steps 459 to 482, the 60 Hz rate limit skips 19 of 24 calls. The producer publishes 5 snapshots across all 3 slots, and the viewer reads 4 while a newer publish replaces `seq 100`.

Across all 900 steps in 3.40 s, the rate limit skips 716 calls and 184 calls write into a free slot. Each snapshot waits a median of 2.80 ms from its call to its publish, and the drop counter stays at 0. The viewer reads 159 snapshots at 49.3 frames per second through zero-copy Metal imports with 0 copies. A newer snapshot replaces the other 25 snapshots before the viewer polls them, and all four mini-views show recorded tensors.

## Sessions and Viewers

The training process acts as a producer. Its first `caliper.*` view call opens a local live session when no route is open yet, unless `CALIPER_SESSION=0` disables that automatic session. The session creates POSIX shared-memory segments, and it writes a session file and makes a socket in the `live/` folder of the data folder ([Folders and Environment](../reference/folders-and-environment.md)). The client updates that file when views change and removes it when the session closes. [Platform and Memory](../development/platform-and-memory.md#live-shared-memory-session-layout) describes the files, the socket, the segments, and the slots.

A viewer lists open sessions, connects to the socket of one session, and receives its segments. It then writes a heartbeat on every poll. The producer performs one atomic load and one clock read to check whether a viewer watches the session. A heartbeat younger than 1 second requests snapshots. When no viewer attaches, the view call returns immediately with no snapshot and no GPU work.

Viewers attach and detach freely while the script trains. Neither side waits for the other side. When a viewer detaches or crashes, its connection ends and the session clears its heartbeat. Snapshots then stop and training continues. The next viewer can attach at once, or after the last pending GPU read of a viewer that detached.

### Session End

When the script closes the session, it marks the session closed, ends the connection, and removes the files of the session. The script does not wait for an attached viewer, and the viewer keeps the last frames. If the script ends without a close, for example from `SIGKILL`, the viewer keeps the last frames and says that the session was lost ([Session End](viewer.md#session-end)).

The shared memory has no name, and the kernel frees it when the script and the viewer have let it go. Thus a crash or a kill of the script leaves no shared memory. The session file stays until the next session list of the data folder, which removes it.

## Producer and Hub Flow

Caliper Py supports two transport families from the same view calls. A local live session writes tensors into shared memory for Caliper App or Caliper Viewer (`caliper-viewer`) on the same machine. A network stream sends reduced snapshots over a loopback WebSocket through `caliper.serve()` or `caliper.connect()`.

In a direct stream, `caliper.serve()` runs a loopback WebSocket server inside the training process. Caliper JS, a notebook widget, Caliper App, or Caliper Viewer connects directly to that script. When the script exits, that server closes.

In a hub setup, `caliper serve` runs as a separate process that outlives individual scripts. Multiple training scripts call `caliper.connect()` and stream as producers into the hub. Viewers connect to the hub, list live and ended runs, and switch sessions without reconnecting. [Network Streaming](network-streaming.md) explains the wire transport and hub relay in detail.

## Snapshot

A local MPS snapshot writes to shared memory on the PyTorch stream. CPU inputs can use a CPU slot. The transport exposes each slot to PyTorch through DLPack. On MPS, the slot is a `kDLMetal` capsule for the segment's `MTLBuffer` at the slot offset. The snapshot plan can copy a payload or compute data such as histogram counts in the slot.

Both processes map the segment as one shared-storage `MTLBuffer`. As a result, the tensor slot in the trainer and the draw source in the viewer share the same physical pages.

The GPU computes each automatic range from the finite values of the data, directly into the slot's metadata area. A points view also computes its bounding box on the device, and a histogram view bins values on the device. Caliper never calls `.item()`, `.cpu()`, or `synchronize()` on the hot path. Always pass device tensors such as `loss` directly to `caliper.series(loss, "loss")` instead of `loss.item()`, because `.item()` forces PyTorch to drain the GPU on every step.

An MPS snapshot can use a local shared slot. A network route also queues a copy into pinned host memory. On Linux, a CUDA device with both pageable-memory attributes can write directly to the shared pages. PyTorch sees each slot as a DLPack `kDLCUDA` tensor. The writer uses `copy_` on the current CUDA stream to preserve the order of the model operations. It publishes the slot after the CUDA event completes.

A Python number starts a new series in CPU memory. A series can move to MPS. Later Python numbers then go into the MPS buffer.

### Slot Ring

Each view owns 3 slots, or 1 slot for a series. The producer writes a new snapshot only into an available slot. A slot is available when all three conditions hold:

- It is not the last published slot.
- The viewer does not hold a claim on it.
- No prior snapshot in that slot still waits for GPU completion.

When no slot is available, the producer drops the new snapshot and increments a drop counter. The ring protects pending writes. A newer completed snapshot can replace an older one before publication.

For MPS the ring records a `torch.mps.Event` after the snapshot. A CPU slot needs no event. CUDA tracks completion separately. The ring checks pending writes in order and stops at the first unfinished write. It can publish the last successful snapshot before that write. Subsequent view calls poll those events, and a background publisher thread also polls every 2 ms while snapshots wait. Thus a snapshot taken before a long training step still reaches the viewer promptly.

The publisher releases its temporary reference to each ring after the poll. Thus an idle publisher cannot keep a server alive after its route closes.

Caliper never blocks on the viewer's GPU reads. The duration of a viewer slot claim depends on the view kind, as [Platform and Memory](../development/platform-and-memory.md#slot-claims) records.

## Sampling and Speed

Each view enforces a rate limit of 60 Hz by default. A call that arrives inside the rate interval returns after a single clock check. The viewer draws the newest completed snapshot of each view at up to 60 frames per second, and it skips older snapshots that completed between frames. A display cannot show more frames than its refresh rate, and every snapshot uses GPU time.

When a script calls `caliper.step()` with GPU programs or subscribed network views, an adaptive cadence controller coordinates passes and view ticks. The cadence covers one-pass programs and piece derive passes, not draw-only pieces. The controller measures the base step time and pass overhead. It spaces passes across steps to target a share of step time ([Views in the Cadence](../agents/gpu-programs.md#views-in-the-cadence)). The sender delivers chunks from the retained series. Old values can expire before delivery.

A busy local slot can cause a skipped snapshot. Synchronous offscreen capture waits for the GPU. In an unsynchronized GPU loop, PyTorch can queue work ahead of GPU execution. A snapshot then completes when the GPU reaches that point in its command queue. Latency grows with queue depth until the script reaches a natural sync point, such as logging or evaluation.

## Display Modes

Caliper Py drives six display surfaces from one set of calls. Every surface shares the same view kinds, names, and snapshot semantics.

<!-- by hand: The window, offscreen and widget functions in Caliper Py and the app, viewer and browser clients determine the routes and processes. Best Fit recommends a use for each mode. -->
| Display Mode | Route | Process Model | Best Fit |
|---|---|---|---|
| Caliper App (**Attach Session**) | Local session or WebSocket stream | Separate desktop process | Full Instruments, panels, and run control |
| Caliper Viewer (`caliper-viewer`) | Local session or WebSocket stream | Lightweight viewer process | Fast grid display and headless CI checks |
| `caliper.window()` | In-process Metal render thread | Same process as script | Quick standalone window during local runs |
| `caliper.offscreen()` | Synchronous offscreen canvas | Same process as script | Deterministic tests and pixel readback |
| Notebook widgets | Loopback WebSocket (`caliper.serve()`) | Browser inside JupyterLab or VS Code | Inline charts and controls inside notebooks |
| Caliper Web | Loopback WebSocket or `caliper serve` hub | Local browser tab | Multi-view grid and hub session switching |

Caliper App or Caliper Viewer is the primary local mode. Because the viewer runs in its own process, the training loop cannot freeze the window or its input. The window still repaints during long training steps and keeps the last frames after the script stops or crashes. Conversely, a viewer hang never interrupts training.

`caliper.window()` opens a window inside the training process without a second binary. A background render thread repaints at 60 Hz, but AppKit delivers mouse, keyboard, resize, and close events only on the main thread. A main-thread view call can process window events when the pump is due. A long interval between calls can delay input. Use `caliper.run(train)` to run training on a worker thread. A process holds at most one in-process window, and closing or crashing the script closes that window.

`caliper.offscreen()` opens a synchronous offscreen canvas with no window. After a synchronous snapshot, Caliper flushes the view update and returns a `ShowStats` object. It requests a frame only when one is due. A call that takes no snapshot can return `False`. Notebook widgets (`caliper.widget()`) and Caliper JS connect over `caliper.serve()` or a hub and update independently while Python executes.

## Limits

Local shared-memory sessions operate on macOS with Metal on Apple silicon. On Linux, Caliper Py can produce a local session, and a CUDA device that reports both pageable-memory attributes writes its slots without a host copy. On Linux, Caliper App attaches to local sessions with Vulkan and CUDA, while Linux has no standalone `caliper-viewer` executable. Windows has no shared-memory path.

<!-- BEGIN generated registry limits live_shm_slots py_default_rate_hz -->
| Limit | Value |
|---|---|
| Number of snapshot ring slots per non-series view in shared memory. | 3 |
| Default snapshot publication rate in hertz for Caliper Py views and scenes. | 60.0 |
<!-- END generated registry limits live_shm_slots py_default_rate_hz -->

A series uses one slot. On Linux, Caliper Py can start a local session without Vulkan or CUDA.

Measured throughput reached 98.3 to 99.5 percent in a separate window and 98.1 to 99.4 percent in attach mode.

The throughput numbers compare 60 Hz live streaming against a commit-matched control on one machine ([Platform and Memory](../development/platform-and-memory.md#live-streaming)).

A local session accepts one viewer at a time because slot claims track one reader. The session refuses a second viewer while the first one is connected, also when the first one is slow. Use `caliper.serve()` or `caliper serve` when multiple viewers must watch one run at once.

A heatmap, image or points view holds the claim on the slot that it shows. A points view also holds the slot before it while the viewer still draws that buffer. With 3 slots, a points ring fills more often than other kinds and can drop snapshots below 60 Hz.

PyTorch does not formally document `torch.from_dlpack` on a foreign `kDLMetal` buffer. Local MPS tests exercise this path on Apple Silicon hardware. A `remove()` call returns without a wait. A `close()` call passes a 1.0 s flush timeout to a local session or window ring before teardown. Retired views keep active slot tensors until their events complete. Each DLPack capsule retains its segment until PyTorch frees the last alias.

Shape and layout checks run when Caliper builds a snapshot. An invalid tensor shape thus raises only when a viewer attaches. In `caliper.run()`, the worker thread cannot register signal handlers with `signal.signal`, and Ctrl-C arrives between Python bytecodes.

## Security

POSIX shared-memory segments and session files use mode `0600`, which restricts access to the same local user. The local socket of a session refuses each other user. A local live session opens no network socket.

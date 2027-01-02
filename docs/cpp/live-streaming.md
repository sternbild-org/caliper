---
kind: concept
---

# Live Sessions

A C++ program opens transports explicitly on a `caliper::Session` or on the process default session.

```mermaid
flowchart TD
    call["Session::show() or series()"] --> router["Session Router"]
    router -->|open_local| shm[("POSIX Shared Memory (macOS and Linux)")]
    router -->|serve or connect| net["Network Sender (WebSocket 3.2)"]
    shm -->|Linux| reader["Headless Session Reader"]
    shm -->|macOS| viewer["Caliper App or Caliper Viewer"]
    net -->|binary frames| remote["Caliper Web, Caliper App, or Hub"]
    shm -->|macOS attach_session| emb["caliper::embed::Core"]
    net -->|attach_url| emb
```

One set of view calls feeds both the local shared-memory route and the network WebSocket route at the same time.

## Session Ownership

Every C++ call runs on a `caliper::Session` instance. For simple binaries, free functions in `namespace caliper` such as `caliper::show()` and `caliper::step()` forward to `caliper::default_session()`.

Create explicit `caliper::Session` objects when one process runs multiple isolated experiments or unit tests. Each `Session` owns its own views, scenes, parameters, actions, local shared-memory segments, and network sender. Call [`close()`](transport-calls.md#session-lifecycle) before destruction to send the last samples. The destructor aborts an open session.

## Local Shared Memory

A call to `session.open_local()` creates POSIX shared-memory segments on macOS and Linux. The sender needs no graphics framework. The segments have no name, and a socket in the `live/` folder of the Caliper data directory gives them to the viewer. The session writes a discovery file in the same folder unless `LocalOptions::write_session_file` is `false` ([Folders and Environment](../reference/folders-and-environment.md)). The session list shows only a session with a discovery file, but a viewer can attach to each token.

On macOS, Caliper App, Caliper Viewer (`caliper-viewer`), and `caliper::embed::Core::attach_session()` connect to that socket and map the control segment and each view segment. The viewer needs the data folder of the session. That call takes it as its second argument, and `Session::local_data_dir()` returns it. Both sides follow the shared-memory layout in [Platform and Memory](../development/platform-and-memory.md#live-shared-memory-session-layout). On Linux, a headless reader can use the same protocol. For example, `mnist_train --mode attach --device cpu` waits for a local reader. It does not start a viewer. The trainer also starts a network server for run controls.

### Viewer Attachment and Heartbeats

An attached viewer writes a timestamp heartbeat into the shared control block on every poll. `Session::attached()` counts an open local session as one attached viewer when that heartbeat stays within 1 second. It then adds any attached WebSocket viewers.

Use `Session::local_attached()` to check only the local heartbeat. One viewer holds the session with its open connection until it releases its last claim. A second viewer gets a refusal, also when the first one is slow. The connection ends when the viewer detaches, exits or crashes, and the next viewer can then attach. The sender clears the heartbeat and the slot claims at that time. A heartbeat timeout cannot release a slot that a GPU can still read.

The calls `close_local()` and `close()` mark the session closed, end the connection of the viewer and remove the files of the session. Existing reader mappings stay valid. If the program dies without these calls, the viewer reports the loss, and the kernel frees the segments when the viewer lets them go. Neither call waits for the GPU. A view call that is in progress during `close_local()`, `open_local()`, `remove()` or a new `offer()` of its view publishes nothing after that call. Its data does not go to the new session or to the new view.

## Latest-Wins Rings

Each local heatmap, image, point cloud, or histogram allocates a snapshot ring in its shared-memory segment. A series allocates one slot with a ring buffer of `kSeriesLocalCapacity` floats. See [Package Constants](caliper-cpp-api.md#package-constants) for the capacity.

When a view call writes a local snapshot, the client selects a slot that is free under these checks:

- The slot is not the last published slot.
- No unfinished write occupies the slot.
- The viewer does not hold an active read claim on the slot.
- The viewer does not hold a previous-frame claim on the slot.

If every slot is busy, the client increments its drop counter and returns immediately. As a result, a slow viewer drops intermediate frames and never stalls the producer loop.

For [Linux CUDA snapshots](zero-copy-tensors.md#linux-cuda-snapshots), the sender reserves the slot before it starts GPU work. When no slot is free, a local-only session starts no GPU work and keeps no data. If a network transport is active, the call copies the tensor to host memory and keeps host data. The sender then records an event on the caller stream after the writes. It keeps the source tensor and its device copy until the event completes.

A separate thread polls the events and never waits for one. For each view, it publishes the newest completed snapshot and gives back the slots of older ones. A snapshot of one view does not wait for another view. In one view, a snapshot waits for the earlier snapshots of that view. The last snapshot needs no further call. Removal, replacement and close prevent publication from the old segment. The sender keeps the mapping until the GPU finishes.

When a write fails after its first GPU operation, the view call throws. The sender gives the slot back after the GPU completes that work, and it never publishes the slot. If no query can prove completion, the sender retains the slot until process exit. Only the destructor of the session waits for GPU work that is still in progress.

## Rate Limits and Non-Wait Behavior

New heatmaps, images, point clouds and histograms default to `kDefaultRateHz` in [Package Constants](caliper-cpp-api.md#package-constants). Audio and local series publication have no default rate limit. A rate check can return `false` before conversion. A concurrent call can also trigger a second refusal after conversion. Set `rate_hz` to `0.0` to snapshot on every call when a slot is free, or set a positive frequency to throttle one view. The step that ends in a hold of the run takes one snapshot of each view at any rate, except for audio.

A series call records every value on open transports and uses `rate_hz` only to pace local shared-memory publication. For views registered with `offer()`, `update_source()` and `trigger_source()` skip the copy when no local default or network subscription selects that source.

## Browser Files

The server uses `StaticFiles::content_type` in `src/protocol/net/http_door.cpp` for the files in the browser folder. The suffix match ignores case. JavaScript modules use `text/javascript; charset=utf-8`. JSON files and source maps use `application/json`. WebAssembly files use `application/wasm`. A file with an unknown suffix uses `application/octet-stream`.

## Limits and Security

A local session supports one viewer at a time. A view name must have at least one byte and fit in the name buffer with its NUL terminator.

<!-- BEGIN checked registry settings live_shm -->
| Setting | Value | Use |
|---|---|---|
| Max views | 64 | Reserve one entry per view in the shared control table. |
| Slots | 3 | Use this many snapshot slots for a view other than a series. |
| Name max | 64 | Allow space in bytes for the view name and the NUL terminator. |
| Session max | 20 | Limit the local run identifier to this many characters. |
| Script max | 128 | Include the NUL terminator in the script name buffer size in bytes. |
| Stats bytes | 256 | Reserve this many bytes per slot for float statistics. |
<!-- END checked registry settings live_shm -->

Every shared-memory segment and session file uses POSIX mode `0600`, which restricts access to the same local user. The local socket refuses each other user. A local session opens no network socket. Use [Network Streaming](network-streaming.md) when multiple viewers attach at once or when your program runs on Windows.

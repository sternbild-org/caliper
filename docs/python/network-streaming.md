---
kind: concept
---

# Network Streaming

Network streams use a loopback WebSocket. A CUDA transfer to host memory can delay the training thread. Viewers include notebook widgets, Caliper JS, Caliper App, and the hub.

```mermaid
flowchart LR
    train["Training Thread"] -->|reduced copy| pump["Pump"]
    pump -->|completed snapshot| sender["Native Sender"]
    sender -->|WebSocket messages| viewer["Viewer"]
    sender -->|WebSocket messages| hub["Hub"]
    hub -->|WebSocket messages| viewer
    viewer -->|requests and events| sender
```

A direct server can use the Python sender when the native sender is unavailable or disabled.

## Components

<!-- BEGIN checked wire_protocol roles -->
| Role | Description |
|---|---|
| `viewer` | Any client that reads the stream and draws views, such as Caliper JS, a notebook widget, Caliper Viewer (`caliper-viewer`), or Caliper App. |
| `producer` | The Python process that calls live views, such as a training script or notebook kernel. `caliper.serve()` starts its loopback server. |
| `hub` | The `caliper serve` process that relays multiple producers to multiple viewers. |
<!-- END checked wire_protocol roles -->

In the producer, the training thread executes model steps and calls `caliper` view functions. The pump runs on the `caliper.net` Python thread. It polls GPU copy events and passes the completed bytes to the sender. The native sender is the `caliper._netio` C++ module. It serves browser assets and sends wire frames without the GIL.

Multiple producers can stream to one hub, and multiple viewers can watch that hub simultaneously. The hub outlives individual scripts and keeps each ended session inspectable. Any viewer built for `caliper.serve()` connects to a hub unchanged ([Roles and Terms](../reference/wire-protocol.md#roles-and-terms)). [Caliper Net](../reference/wire-protocol.md) defines every version 3 message on the wire.

## Calls and Transports

A script calls `show()`, `points()`, `series()`, `histogram()`, `scene()`, and `watch()` once, regardless of which viewers attach. Routes can skip snapshots when no viewer watches, the interval has not elapsed or space is short. The server can still collect series values, and a scene can retain static data for later viewers. Local sessions write to shared memory and in-process windows use a local render thread ([Live Sessions](live-streaming.md)). The network route sends copies over a loopback WebSocket.

The view calls use the same names and arguments. A network subscription can further limit the update rate. On a system with all three viewers, the same training script can display in Caliper App, a notebook widget, and Caliper JS at the same time.

Local transports share physical tensor pages with zero copies ([Zero-Copy Tensors](zero-copy-tensors.md)). The network route uses host memory to encode each snapshot as a binary wire frame.

In a browser, each `<caliper-view>` element selects its renderer per view ([Renderer Selection](../web/browser-elements.md#renderer-selection)). In automatic mode, a single supported view from a URL or replay can use WebAssembly when WebGPU supplies an adapter. The element must also find the assets and mount the view. Without a WebAssembly handle, the element uses Canvas 2D for supported views and shows a notice for scenes. Both paths share selection, picking, and hover gestures in source coordinates, so `widget.selection` and `server.events()` never depend on the browser renderer.

## Device-Side Reduction

Training tensors can exceed what a viewer needs to draw. Under the default budget, a heatmap pools to at most 512 by 512 values, or 1 MiB ([Data Views](data-views.md)). For MPS, the network route reduces tensors on the device before it copies each snapshot into pinned host memory. For CUDA, `sdk/python/caliper/_convert.py` detaches tensors and copies them to the CPU before data views and wire encoding. It also copies same-device point labels to the CPU before wire encoding.

The producer computes tensor reductions. See the MPS measurements in [Platform and Memory](../development/platform-and-memory.md#live-streaming).

## Latest-Wins Delivery

Each snapshot carries the newest state of one view together with a sequence number. The sender delivers one data frame at a time per connection and keeps at most one pending snapshot per subscription. When a newer snapshot arrives before the previous one leaves, the newer snapshot replaces the pending one. A slow viewer receives fewer frames rather than stale frames, and producer memory stays bounded.

Producer state updates for controls, selections, view lists, program states, and session lists also coalesce in place while a slow socket drains. Slow viewers thus stay connected instead of a disconnect with close code 1008.

Series use deltas. Scene resources also have their own delivery order. Each series message carries an absolute start index and a bounded chunk of values. A hub can send part of a series again after a change to a value with a step stamp. The sender combines pending values, but a slow subscriber can miss values that expire from the ring.

The producer retains the newest 1,048,576 values per series whether or not a viewer subscribes, exceeding the protocol minimum of 4,096. A viewer that joins late receives that retained history first and then continues with live deltas. Because every delta carries an absolute index, a late viewer draws the exact same curve.

The producer sends snapshots only for views with active subscriptions. For a named CUDA view, offer registration or refresh can copy tensors to the CPU before the producer checks for a subscription.

## Non-Blocking Training

An MPS view call queues device-side reduction and a non-blocking copy into pinned host memory. A CUDA view call can wait for the copy to the CPU. Encoding and socket I/O run outside the training thread. A slow viewer or a disconnect never blocks training. Pass `loss.detach()` or `loss` directly to avoid the GPU synchronization in `loss.item()`.

To minimize GIL contention, `caliper._netio` moves HTTP serving, framing, coalescing, and socket sends onto a C++ thread ([Native Modules](native-modules.md)). Due views snapshot together on a shared tick. When a watched script calls `caliper.step()` with GPU programs active, the adaptive cadence controller sets those ticks. Fast loops typically tick a few times per second while every series value arrives in batches ([Views in the Cadence](../agents/gpu-programs.md#views-in-the-cadence)). Scripts without `caliper.step()` tick on the clock at up to 60 Hz.

Individual view rates and viewer `max_rate` settings throttle subscriptions down without raising the tick rate. When a new server falls back to Python because `caliper._netio` is absent, it announces the fallback once per process. Set `CALIPER_NETIO=0` before server creation to select Python without the notice. An existing sender stays in use. Measured overhead for both senders appears in [Platform and Memory](../development/platform-and-memory.md#live-streaming).

## Remote CUDA Streams

A training script on a remote Linux machine with CUDA or NVIDIA GB10 streams to macOS over an SSH tunnel. Start `caliper.serve()` inside the remote training script, or start `caliper serve` on that machine and call `caliper.connect()`. Both modes bind only to `127.0.0.1` and print a private HTTP URL with a token. Because traffic travels over SSH to local loopback, the remote server never exposes a public network port.

```sh
ssh -L <port>:127.0.0.1:<port> <user>@<host>
```

Run that SSH command on your local machine to forward the remote loopback port to `127.0.0.1:<port>`. On macOS, attach Caliper App with [`caliper --url -`](stream-links.md#stream-attachment), or paste the URL into **Sessions** in Caliper App. You can also open the same `http://127.0.0.1:<port>/?token=<token>` URL directly in Caliper Web. Keep the token private and out of shared logs because any local client with that URL can access the stream. The URL of `caliper.serve()` gives the right to watch. To control the remote script, read the link with the right to control from its [stream file](stream-links.md#rights-of-a-link) over SSH. Pass that link through [`caliper --url -`](../reference/cli.md#ssh-stream-attachment).

Caliper App shows the round-trip time of the stream connection in its status bar. The measurement includes application and SSH tunnel time. See [Session Timing](viewer.md#session-timing).

## Limits

Network streaming delivers reduced snapshots over loopback on one machine or through SSH port forwarding with the following bounds.

<!-- BEGIN generated registry limits py_net_max_control -->
| Limit | Value |
|---|---|
| Maximum unread non-coalesced control frames queued per peer before close 1008. | 65536 |
| Maximum inbound peer messages queued for Python processing per native connection. | 256 |
<!-- END generated registry limits py_net_max_control -->

The native sender closes the connection with code 1008 if the peer floods it with requests and leaves replies unread.

The server runs on macOS and the Linux aarch64 training build. It binds to `127.0.0.1`. Remote viewers connect through SSH port forwarding. MPS copies data after reduction on the device. CUDA copies data to the CPU for the snapshot.

Browsers draw snapshots and run no model code or library instruments. Browsers copy snapshots from WebAssembly memory to the browser GPU process. Tests run headless Chromium on SwiftShader and Apple GPUs at device pixel ratios of 1 and 2. Without WebGPU, the browser uses Canvas 2D.

<!-- BEGIN checked registry viewer-settings -sMAXIMUM_MEMORY data_view selection -->
| Setting | Declaration | Effect |
|---|---|---|
| `-sMAXIMUM_MEMORY` | `2048MB` | Limits the WebAssembly heap to 2,048 MiB. |
| `data_view` | `traitlets.Dict().tag(sync=True)` | The notebook and the browser exchange data views through Jupyter messages between cells. Widget pickers use the live stream. |
| `selection` | `traitlets.Dict().tag(sync=True)` | The browser sends the latest selection through Jupyter messages. The kernel reads it between cells. |
<!-- END checked registry viewer-settings -sMAXIMUM_MEMORY data_view selection -->

A canvas with focus accepts pointer, wheel, keyboard and text input. It has no support for the clipboard, multi-touch or screen readers.

One WebSocket delivers frames in order. A large snapshot delays subsequent frames. With one or two viewers, MPS kept 95.4 to 99.0 percent of the throughput of a control with the same commits. See [Platform and Memory](../development/platform-and-memory.md#live-streaming).

## Security

The server binds exclusively to `127.0.0.1`, restricting connections to local processes. Each start makes two random tokens, one to watch the run and one to control it. The WebSocket stream requires one of them. Static viewer assets contain no run data and serve without the token, and the page reads its token from its own URL.

Treat the printed stream link like a password because any local client with that token can read views while the server runs. The server validates the `Host` header on HTTP requests and the `Origin` header on WebSocket upgrades, blocking cross-site requests and DNS rebinding from unrelated browser tabs.

The stream carries view data, subscriptions, data view requests, viewer events, run controls, scenes and program messages. It never executes arbitrary viewer code and never carries host shell commands. Traffic stays unencrypted because sockets never leave loopback.

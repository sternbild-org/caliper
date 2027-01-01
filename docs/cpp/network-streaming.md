---
kind: concept
---

# Network Streaming

Network streaming delivers live views, 3-D scenes, selections, controls, and GPU programs from a C++ process over loopback WebSocket. The transport implements the [Caliper Net](../reference/wire-protocol.md) version 3.2 directly inside `libcaliper_cpp` with no Python runtime and no GIL.

```mermaid
flowchart LR
    app["C++ Producer Thread"] -->|snapshots and series| sender["NetSender I/O Thread"]
    sender -->|WebSocket /v3/stream| viewer["Caliper Web or Caliper App"]
    sender -->|upstream WebSocket| hub["Hub (caliper serve)"]
    hub -->|WebSocket /v3/stream| viewer
    viewer -->|subscriptions and controls| pump["Session Pump Thread"]
    pump -->|state updates| app
```

Background threads perform socket reads and coalesced writes, and they encode snapshot and series frames. The caller thread encodes control and selection frames before it queues them. It also encodes the scene frames that the connection takes at once. The pump thread of the session encodes the scene messages that wait. As a result, the producer loop never waits on a viewer.

## Direct Server and Hub Modes

A `caliper::Session` supports two network topologies from the same view calls, and one session can run both at once:

- **Direct server (`serve()`):** Opens a loopback HTTP and WebSocket server on `127.0.0.1` inside the C++ process. Set `ServeOptions::port` to `0` for an ephemeral port, or pass a fixed port. Pass `ServeOptions::assets_dir` if the server should also serve Caliper Web static files.
- **Hub producer (`connect()`):** Opens an upstream WebSocket client to a standalone `caliper serve` hub ([Network Streams](stream-links.md)). The hub relays multiple C++ and Python producers to multiple viewers and retains ended runs for inspection.

When you call `serve()` without custom tokens, the session makes a random 16-byte hex token to watch the run and another one to control it. Call `session.url()` for the browser link and `session.stream_url()` for the `/v3/stream` WebSocket link. Both give the [right to watch](stream-links.md#rights-of-a-link). When you call `connect()`, `session.wait_connected()` waits up to a timeout until the upstream handshake succeeds.

## Capability Negotiation

After the WebSocket upgrade, the viewer sends `HELLO`. The session replies with `WELCOME`. These messages exchange the capability flags for [Caliper Net 3.2](../reference/wire-protocol-3-2.md).

The session advertises controls independently of the control option. For a direct viewer that supports controls, the server uses its control setting. For an upstream link, the hub must also grant control in its welcome message. The session has one control setting for both, and a call of `serve()` or `connect()` changes it only when its option `control` has a value. A new setting counts at once for each open connection. The session has one setting for GPU programs, which permits them at the start. The option `programs` of `serve()` and `connect()` changes it only when it has a value, and `enable_programs()` changes it directly. The session advertises `programs` while the setting permits them, and each open connection learns a new setting. A setting that permits no programs also removes the installed ones. It advertises `interventions` only when enabled through `enable_interventions(true)`. Viewers that advertise `scene_pieces` receive packed 3.2 piece resources for scene geometry, while viewers without that flag receive cameras, transforms, class tables, and clears.

## Program Outputs

The session publishes the output of a GPU program at `step()`. A tensor or pixels output is the view `program.<id>`, and a geometry output is a batch of its scene. A 2-D scene takes the first two columns of the positions. When a program writes colors and values, the scene takes the colors. When a view cannot take an output, the step continues and the program stays installed. The session then writes the reason to the standard error, one time for each program.

## Latest-Wins Snapshots and Data Views

Caliper C++ applies the [subscription rate limit](../reference/data-view-messages.md#subscribe) to both scene and data updates. A lower request keeps its own rate.

Each network subscription tracks its own data view JSON, such as slices, dimension reductions, mosaic tiles, or extent budgets. Subscriptions that resolve to the same data view share one group. Thus the session computes each distinct snapshot once.

The sender keeps at most one queued snapshot per subscription group. When a newer snapshot arrives before the socket drains, the newer snapshot replaces the older one in place. Producer state updates for view lists, controls, selections, and program statuses also coalesce in place. As a result, a slow viewer never fills producer memory.

For each entity path and part, the sender keeps the newest scene update until the subscription can accept it. The `seq` field of `SCENE_UPDATE` identifies the update. A heartbeat checks the connection and does not confirm delivery of scene data.

If no viewer subscribes to a view, no network snapshot encodes for that view. A late subscriber receives the current view list, the latest snapshot or getter result for each subscribed view, and any retained scene state.

## Series History Buffer

Scalar curves cannot drop samples without plot gaps. With a network sender active, `series()` appends values to its ring buffer before any viewer attaches.

The default capacity in floats is `kSeriesNetworkRetain` in [Package Constants](caliper-cpp-api.md#package-constants). Use `ServeOptions::series_retain` or `ConnectOptions::series_retain` to change the capacity. The protocol sets a [minimum capacity](#security-and-limits) for each series.

Each series message carries an absolute start index and a bounded chunk of retained values. An expired value can leave a gap. A late viewer receives the retained history first and then continues seamlessly with live deltas.

## Remote CUDA Streams

On Linux, CMake builds `libcaliper_cpp.so` for headless network sessions with `caliper::Session::serve()` and `caliper::Session::connect()`. In a network-only session, `update_source()` and `trigger_source()` synchronize `<caliper/torch.hpp>` CUDA tensors on the caller thread only for subscribed sources. In that mode, unthrottled `show()`, `points()`, `series()`, `histogram()`, enabled `audio()`, and scene calls synchronize them on the caller thread even without viewers. Because the sender binds only to `127.0.0.1`, a remote Linux machine with CUDA or NVIDIA GB10 streams through an SSH tunnel. Run `ssh -L <port>:127.0.0.1:<port> <user>@<host>` on your local machine to forward the remote loopback port.

<!-- recipe -->
```sh
ssh -L <port>:127.0.0.1:<port> <user>@<host>
```

After the tunnel opens, attach Caliper App on macOS with [`caliper --url -`](stream-links.md#viewer-attachment) or open the same URL in Caliper Web. This URL gives the [right to watch](stream-links.md#rights-of-a-link). For run control, use the link that `serve()` writes into the file of `CALIPER_RUN_LINK_FILE`. The remote `libcaliper_cpp.so` binary still binds only to loopback while SSH encrypts traffic between both machines. Headless Linux sessions support views, scenes, and run control, while `Caliper::Embed` targets macOS and Windows and `libcaliper_producer.dylib` targets macOS only.

## Security and Limits

The network sender binds exclusively to `127.0.0.1` and accepts loopback connections only. HTTP requests must supply a loopback `Host` header. A WebSocket upgrade requires an allowed host and the watch token or the control token. If the request includes `Origin`, the server also checks it.

The shared HTTP listener uses the [nginx 1.28.0 defaults](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_core_module.c).
It allows 60 seconds for the complete request head and 60 seconds between body reads or response writes.
An incomplete head or idle body receives HTTP 408.
The listener applies the head limit before it can identify a WebSocket upgrade.

The WebSocket client allows 10 seconds for TCP connect and HTTP upgrade together.
Close allows 10 seconds for the peer after queued local output and the close frame leave the socket queue.
These values match [websockets 15.0.1](https://websockets.readthedocs.io/en/15.0.1/reference/asyncio/client.html).
Queue age has no cutoff.
A blocked socket write uses the [nginx send timeout](https://nginx.org/en/docs/http/ngx_http_core_module.html#send_timeout) of 60 seconds, and each successful write resets that interval.

The server applies `ServeOptions::max_connections` at the `HELLO` message. It defaults to `kDefaultMaxConnections` in [Package Constants](caliper-cpp-api.md#package-constants).

<!-- BEGIN generated registry limits wire_series_retain -->
| Limit | Value |
|---|---|
| Minimum retained value count that a producer keeps per live series view. | 4096 |
<!-- END generated registry limits wire_series_retain -->

The Caliper C++ sender and Caliper Py use the same size for each `RESOURCE` part of a large scene resource.

<!-- BEGIN generated registry copies sdk/cpp/src/scene_packer.cpp -->
| Limit | Value |
|---|---|
| Chunk size for streaming large published scene and piece resources in Caliper Py. | stream_parts (part_bytes=8 MiB) |
<!-- END generated registry copies sdk/cpp/src/scene_packer.cpp -->

The endpoint for Caliper Net wire protocol 3.2 is `/v3/stream`.

Traffic stays unencrypted because connections never leave loopback. Treat any printed URL or token as a local secret, especially when the session enables run control.

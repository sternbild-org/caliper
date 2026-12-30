---
kind: procedure
---

# Network Streams

A C++17 program streams views over loopback WebSocket with `serve()`. It can also link to a `caliper serve` hub with `connect()`. See [Network Streaming](network-streaming.md) for the transport design and [Session and Transport Calls](transport-calls.md) for full option tables.

```mermaid
sequenceDiagram
    participant App as C++ Program
    participant Hub as Hub (caliper serve)
    participant View as Viewer
    App->>Hub: connect(url) over WebSocket 3.2
    View->>Hub: attach with token
    App-->>Hub: views, snapshots, series, scenes
    Hub-->>View: relayed frames
    View->>Hub: controls and selection
    Hub->>App: forwarded requests
```

Both direct servers and hubs speak Caliper Net wire protocol 3.2 on `/v3/stream` and accept the same viewer flags.

## Direct Loopback Server

Start an embedded server inside your program with `caliper::serve()` or `Session::serve()`:

<!-- fragment: Place the server and output statements in a host function. Keep the session alive while the host publishes views. -->
```cpp
#include <caliper/caliper.hpp>
#include <iostream>

caliper::ServeOptions opts;
opts.port = 0;            // ephemeral loopback port
opts.script = "trainer";
opts.control = true;

caliper::Session session;
session.serve(opts);

std::cout << "Web link:    " << session.url() << "\n";
std::cout << "Stream link: " << session.stream_url() << "\n";
```

The server binds exclusively to `127.0.0.1` and makes a random 16-byte hex token for each of `opts.token` and `opts.control_token` that is empty. Set `opts.control = false` to refuse control to every viewer. Set `opts.assets_dir` to a folder of Caliper Web files if you open `session.url()` in a browser directly.

## Rights of a Link

The token of a link decides what a viewer may do. `session.url()`, `session.stream_url()` and `session.token()` give the right to watch. A viewer with this right receives the views and the state of the run, and it can select. An agent can read the output of a program, thus these names never give more.

Each viewer reads the script name, the view names and the parameters, thus do not put a link or token into a name or value.

A viewer needs the control token to pause the run, change parameters, run actions or install GPU programs. The session gives this token in two ways:

- **Private file:** set `CALIPER_RUN_LINK_FILE` to a path before you start the program. `serve()` writes the link with the control token into this file with mode `0600`. Pass the content of the file to [`caliper --url -`](#viewer-attachment).
- **Token of your program:** set `opts.control_token` to a random secret of at least 128 bits, and give it to a viewer that your program starts. Do not print it.

The mode of the private file protects the link from other users of the computer. It does not protect the link from an agent that has its own file access and runs as you.

`core.attach(session)` of [Caliper::Embed](embed-calls.md) needs no link, because its viewer runs in the same process. It has the right to control.

## Viewer Attachment

Attach Caliper App or Caliper Viewer (`caliper-viewer`) to `stream_url()`. Put the link into a private file, or use the file of `CALIPER_RUN_LINK_FILE`. With `--url -`, the program reads the link from standard input:

<!-- recipe -->
```sh
caliper --url - < "$LINK_FILE"
```

Run a headless verification check with Caliper Viewer (`caliper-viewer`):

<!-- recipe -->
```sh
caliper-viewer --headless --url - --exit-after 5 --stats < "$LINK_FILE"
```

Both programs also take the link as an argument, `--url <link>`. Each user of the computer can read the arguments of a process, thus use this form only on a computer that you do not share.

In Caliper App, you can also click **Attach Session**, paste either `session.url()` or `session.stream_url()`, and click `Attach link`.

## Hub Connection

Start a persistent `caliper serve` hub when several binaries stream at once or when you inspect runs after exit:

<!-- recipe -->
```sh
caliper serve --port 7340
```

Pass `--allow-control` to `caliper serve` if viewers should pause sessions, change parameters, or run actions through the hub. Such a viewer needs the link `url` of the hub file, because the printed link gives only the [right to watch](../python/stream-links.md#rights-of-a-link). Then connect your C++ program to the hub URL, with the key `token` of the hub file as `hub_token`:

<!-- fragment: Include `<caliper/caliper.hpp>` and `<iostream>` in the host program. In a host function, supply a running hub URL and its `hub_token`. -->
```cpp
caliper::ConnectOptions copts;
copts.token = hub_token;
copts.script = "sim-worker-1";
copts.session_id = "sim-run-1";

caliper::Session session;
session.connect("ws://127.0.0.1:7340/v3/stream", copts);

if (!session.wait_connected(5000)) {
    std::cerr << "hub not ready yet, background reconnect stays active\n";
}
```

`connect()` adds `/v3/stream` to an HTTP or WebSocket URL with an empty or root path. It adds a nonempty token unless a query field starts with the literal text `token=`. The connection and retries run in the background. The call first waits for a previous upstream thread to exit. Call `session.disconnect()` to detach from the hub while local views stay active, or call `session.close()` at program exit.

## Local Shared Memory

On macOS and Linux, a program can open a local POSIX shared-memory session alongside or instead of a WebSocket server:

<!-- fragment: Include the Caliper C++ header and supply `session` in the host function that opens the local transport. -->
```cpp
caliper::LocalOptions lopts;
lopts.script = "trainer";
session.open_local(lopts);
```

On macOS, and on Linux with Vulkan and CUDA, **Sessions** in Caliper App lists that local session from its session file. Select that session to attach, or use a [headless reader](live-streaming.md#local-shared-memory) on Linux without Vulkan and CUDA. Call `session.close_local()` or `session.close()` to mark the session closed and end the viewer connection. Those calls also release producer mappings and descriptors, and remove the session, lock, and socket files. Shared-memory segments keep no filesystem name, and the kernel frees them when no process holds them.

## Error Reference

<!-- by hand: No declaration maps the symptoms to their causes and remedies. -->
| Symptom | Cause | Remedy |
|---|---|---|
| Connection refused | Port closed or program exited | Check `session.port()` and keep `Session` alive |
| HTTP 403 on WebSocket upgrade | Token mismatch | Copy the current `session.stream_url()` token |
| Control requests return `forbidden` | The link gives the right to watch, or the server or hub refuses control | Use the [control token](#rights-of-a-link), keep `opts.control = true` and start the hub with `--allow-control` |
| `open_local()` throws `std::runtime_error` | Unsupported platform, session name in use or no space for the control segment | Check the error and the shared memory space. Use `serve()` or `connect()` on Windows |

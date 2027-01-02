---
kind: procedure
---

# Caliper Viewer Attachment

A viewer attaches to an active Python script or notebook, displays its live views, and detaches while the script trains. Install Caliper Py and optional notebook dependencies through [Installation](../introduction/installation.md).

```mermaid
sequenceDiagram
    participant S as Script
    participant F as Session File
    participant V as Viewer
    S->>F: write file at first call
    V->>F: list sessions
    F-->>V: session token
    V->>S: attach and write heartbeat
    S-->>V: snapshots in shared memory
    V->>S: detach and clear heartbeat
    S->>F: remove file at close
```

Local sessions use shared memory on macOS and Linux. Caliper App attaches to them with Metal on macOS and with Vulkan and CUDA on Linux. In-process windows on macOS and notebook widgets provide views inside the script or Jupyter interface.

## Session List

A local producer writes a JSON file and makes a socket in the `live/` directory of the Caliper data folder ([Folders and Environment](../reference/folders-and-environment.md)). The data folder defaults to the app-data folder and follows `$CALIPER_DATA_DIR` when set. Session tokens take the form `clp-41222-9f03ab`.

<!-- recipe -->
```sh
ls ~/Library/Application\ Support/Caliper/live/
```

A viewer finds a session only in the data folder of the script, also by its token. If a script sets `CALIPER_DATA_DIR`, pass `--data-dir` to Caliper Viewer (`caliper-viewer`) or set it for Caliper App. Inside Python, `caliper.session()` returns the open session object, and another process can list active sessions and prune stale ones:

```python
from caliper import live

for entry in live.list_sessions():
    print(entry["pid"], entry["script"], entry["session"], entry["view_count"])
```

Each entry also includes `alive`, `protocol`, `compatible`, `start_unix_ms`, `viewer_pid`, and `path`. Use `path` to find the file. Two Linux sessions can report the same PID. When the PID matches more than one session, select a row or use the session token.

## Caliper App Attachment

1. On the Caliper App landing screen, click **Attach Session** in Projects.
2. Highlight a live session or stream row with the arrow keys and press Enter, or click **Attach**.

The Sessions section lists both shared-memory sessions and local `caliper.serve()` streams ([Caliper Viewer](viewer.md#session-list)). The app selects the first available row when it first appears. If the list order changes, the selection stays with the same session. If that session leaves the list, the selection stays empty until you select a row.

With no selection, **Attach** is disabled and Enter does nothing. You can attach from a row only if the last frame showed that selection. Rows that cannot attach appear dimmed with **Attach** disabled.

While the app waits for a stream, **Cancel** replaces **Attach** for a row or **Attach link** for a link. If you double-click another stream, **Cancel** replaces **Attach** for the new row. For a stream from another data directory or a hub, follow [Network Streams](stream-links.md).

To attach automatically at app launch, set `CALIPER_AUTOATTACH=<pid>`:

<!-- recipe -->
```sh
CALIPER_AUTOATTACH=41222 CALIPER_WINDOW_SIZE=1440x900 caliper
```

## Standalone Caliper Viewer

On macOS, the Caliper Viewer binary (`caliper-viewer`) ships inside the package, and `caliper.live.viewer_executable()` returns its path (`$CALIPER_VIEWER` overrides it). Linux packages omit `caliper-viewer`, thus `viewer_executable()` raises `FileNotFoundError` unless `CALIPER_VIEWER` or an explicit path names a binary. Without flags, `caliper-viewer` opens a session picker window. With `--session <token>`, it attaches at once and exits with status 2 if no session matches:

```sh
caliper-viewer --session clp-41222-9f03ab
```

To launch `caliper-viewer` directly from Python in its own process group, call `caliper.session(auto_launch=True)`. `Ctrl-C` then does not close it:

```python
sess = caliper.session(auto_launch=True)
sess.wait_attached(15.0)
```

## In-Process Window

Call `caliper.window()` before training to open a Metal window inside the Python process. Because macOS sends window events only to the main thread, run training on a worker thread with `caliper.run()`. Call `caliper.spin()` afterward to hold the window open:

<!-- fragment: Supply the training function, model, optimizer and data loader on a Mac with Metal. -->
```python
caliper.window(1280, 800, title="caliper: mnist")
result = caliper.run(train, model, optimizer, train_loader)
caliper.spin(3.0)
```

A process can open at most one in-process window. See [MNIST](../examples/mnist.md) for a script that switches between `window`, `app`, and `attach` modes from the command line.

## Notebook Widgets

Inside JupyterLab or VS Code notebooks (with the `caliper[notebook]` extra from [Installation](../introduction/installation.md)), `caliper.widget()` and `caliper.controls()` embed live views directly in cell outputs. Each widget connects straight to the loopback WebSocket of `caliper.serve()` and continues updating while a training cell runs:

<!-- fragment: Supply a notebook and a producer for the loss, filter and embedding views. -->
```python
from ipywidgets import HBox, VBox

loss_w = caliper.widget("loss", "series", height=220)
filters_w = caliper.widget("conv1.filters", "heatmap", height=280)
emb_w = caliper.widget("embedding", "points", height=280)
VBox([caliper.controls(), loss_w, HBox([filters_w, emb_w])])
```

If no server runs yet, `caliper.widget()` or `caliper.controls()` starts `caliper.serve()` automatically. Open the printed URL in a Caliper JS tab at the same time. A widget of `caliper.widget()` watches the script. The panel of `caliper.controls()` can also control it. The kernel gives this right to the panel in a message that the notebook file does not store. Call `caliper.session(script_name="mnist_notebook")` to attach Caliper App to the same kernel as well.

Read interactive selections or request a different data view from Python using widget traits:

<!-- fragment: Use the embedding and filter widgets from the preceding cell. -->
```python
print(emb_w.selection)
filters_w.data_view = {"index": {"filter": 3}}
```

Because Jupyter delivers widget traits between cell executions, `emb_w.selection` updates after a running cell finishes. To read selections while a cell runs, register an item space with `caliper.items()` and read `space.selection` ([Script Control](script-control.md)). Call `caliper.close()` to stop the stream server and close any open session, window, offscreen canvas, or hub connection.

## Detachment

Click **Detach** on the Caliper App live page or in Caliper Viewer. Detachment drops views, releases shared-memory slot claims, and closes the connection to the script. The script continues to run. Other routes can still take snapshots, and the network route can retain series values.

In Caliper App, click **Home** to leave the live page and keep the session attached. Click **Live Page** to return. When you select another stream, the current session stays attached until the new stream answers. Click **Cancel** to keep the current session. Series views keep prior values across detach and reattach, but values logged while no viewer attaches are not recorded on shared-memory sessions.

## Troubleshooting

<!-- by hand: No declaration maps the symptoms to their causes and remedies. -->
| Symptom | Cause | Remedy |
|---|---|---|
| `attach failed` in the Event Log | Another viewer holds the session, the session closed, or the renderer has no device | Detach the active viewer or select another session |
| `caliper-viewer` exits with status 2 | The data folder has no such session, another viewer holds it, or the connection failed | Check the session token, `--data-dir` or `CALIPER_DATA_DIR`, and the reported error |
| Session missing from list | Script and viewer use different `CALIPER_DATA_DIR` values | Start the viewer with the same data directory |
| `Attach` button disabled | No selection, or the row shows `viewed`, `viewed by <pid>`, or `protocol vN` | Select an available row. See [Caliper Viewer](viewer.md#session-list). |
| `widget.selection` stays empty during training | Jupyter syncs widget traits only between cells | Wait for cell completion or read `ItemSpace.selection` |

Shared-memory attachment works on macOS with Metal and on Linux with Vulkan and CUDA ([Live Sessions](live-streaming.md#limits)). It runs on the local machine for the same user, with one viewer per session. Notebook widgets and Caliper JS use loopback. For a remote kernel, forward the server port to the browser host. For a page with an HTTP or HTTPS `Origin`, the server requires `localhost`, `127.0.0.1` or `[::1]`.

---
kind: procedure
---

# Network Streams

A script streams live views over a loopback WebSocket directly with `caliper.serve()` or routes multiple runs through a persistent `caliper serve` hub with `caliper.connect()`. Caliper Py setup lives in [Installation](../introduction/installation.md), and the network transport design lives in [Network Streaming](network-streaming.md).

```mermaid
sequenceDiagram
    participant S as Script
    participant F as Stream or Hub File
    participant V as Viewer
    S->>F: register stream link
    V->>F: read file or pasted link
    V->>S: connect with token
    S-->>V: views and snapshots
    S->>F: remove file at close
```

Viewers attach to a single script or a hub with the same Caliper Net links and command-line flags.

## Single-Script Server

Start an embedded loopback server inside any training script or notebook with `caliper.serve()`:

```python
--8<-- "sdk/python/tests/test_stream_examples.py:server"
```

The server binds to `127.0.0.1` on an available port (or a specific `port=`), makes two random tokens, and prints the Caliper Web link `http://127.0.0.1:<port>/?token=<token>`. This link gives the [right to watch](#rights-of-a-link). It prints nothing when [`CALIPER_RUN_LINK_FILE`](#rights-of-a-link) names a file for the link, or in a [managed run](../agents/managed-runs.md#logs-and-files). Pass `control=False` to refuse control to every viewer. Call `server.close()` or `caliper.close()` to send the last samples before BYE and the close frame. A value that another thread gives after the start of the close does not enter the stream.

An orderly close waits for socket output and the peer close or a link failure. Blocked output with no progress for 60 seconds, or a close frame with no answer for 10 seconds, is a link failure. To interrupt a close, call `server.abort()` from another thread. Abort discards queued output and never waits for the viewer. The first request sets the reason. A second stop interrupts the wait. If a GPU program compiles at that time, the script ends after the compile, also after a second stop.

After a close, `server.stats()["last_close"]` gives the end of the last connection. The fields `requested_code` and `requested_reason` give the first close that the server requested, and they are absent when it requested none. The fields `code` and `reason` give the close frame of the viewer. Without one, `code` is 1006 and `reason` gives the cause. The field `initiated_here` is true when the server started the close.

The field `delivery` gives `sent` when the socket took all output through the close frame, and otherwise `lost`. The field `unsent_bytes` counts bytes left in the queue. [Owners and Ends](../development/owners-and-ends.md#connections) lists the causes, and [Close Codes](../reference/wire-protocol.md#close-codes) lists the codes.

### Rights of a Link

The token of a link decides what a viewer may do.

- **Right to watch:** the printed link, `server.url`, `server.stream_url` and `server.token` give this right. The viewer receives the views and the state of the run, and it can select. Its run controls are disabled.
- **Right to control:** the viewer can also pause the run, change parameters, run actions and install GPU programs. Caliper writes this link only into private files.

Each viewer reads the script name, the view names and the parameters, thus do not put a link or token into a name or value.

An agent can read the output of a script, thus no public name of the server gives the control token. Select the script in **Sessions** of Caliper App to control a run on this computer. The app reads the control link from the stream file. A page or a program of your own can read the same link from the key `stream_url` of that file. Keep this link out of each log and each shared file.

A `caliper serve` hub has the same two rights. The link that it prints gives the right to watch. The link `url` in its [hub file](#hub-startup) can also control the scripts when the hub started with `--allow-control`.

To give the link of a script a file of your own, set `CALIPER_RUN_LINK_FILE` to a path in an existing folder before you start the script. `caliper.serve()` then writes the link with the right to control into this file with mode `0600`, and it prints nothing. Use this form when the output of the script goes into a log.

The file mode protects this link from other users of the computer. It does not protect the link from an agent that has its own file access and runs as you.

### Stream Listing

The server writes one JSON file with mode `0600` in `streams/` under the [Caliper data directory](../reference/folders-and-environment.md). Its key `stream_url` holds the link with the right to control. Only the owner can access this folder (mode `0700`). On Linux, the file name includes the session ID. Other platforms use `<pid>.json`. The server removes the file on close.

The **Sessions** list in Caliper App reads `streams/` and displays each active stream with state `stream`. Caliper Viewer (`caliper-viewer`) does not list stream files. The app accepts a stream file only when all four checks pass:

- The file belongs to the same user with no group or world read bits.
- The hostname matches the name of this computer. On Linux, the boot ID and the network namespace must also match.
- On Linux, the server holds the file lock. On macOS the process ID must be live. The reader also compares start times when both are available.
- The link targets `127.0.0.1` on the recorded port.

The app removes stale files when it lists streams. Linux readers skip version 1 records because these records have no lock. To attach to an older server, use its stream link.

### Link Forms

Attach to a stream from another data directory or a hub with the printed link. The link then gives the right to watch. Caliper App and Caliper Viewer accept both forms, and `localhost` can replace `127.0.0.1`:

- **Caliper Web link:** `http://127.0.0.1:<port>/?token=<token>`
- **WebSocket stream link:** `ws://127.0.0.1:<port>/v3/stream?token=<token>`

When a hub holds multiple sessions, append `&session=<session id>` to select one run. When a hub holds one live session, viewers attach to it automatically.

### Stream Attachment

1. In Caliper App, click **Attach Session**, select a listed stream row, and press Enter. Or paste a link below the session list and click `Attach link`.
2. To open Caliper App directly on a stream, put the link into a private file and pass `--url -`. The app reads the link from standard input:

```sh
caliper --url - < "$LINK_FILE"
```

3. To attach Caliper Viewer (`caliper-viewer`) or run a headless CI check, pass `--url -` in the same way:

```sh
caliper-viewer --headless --url - --exit-after 5 --stats < "$LINK_FILE"
```

While Caliper App waits for the server, the current page stays open and accepts input. The Event Log shows `Attaching to <link>` without the query string. Click **Cancel** in place of **Attach** or **Attach link** to keep the previous attachment. If the connection fails, the Event Log gives the reason.

A server can answer before it has a session for the link. Caliper App then opens the live page, which shows the reason, for example `the server holds no live session yet`. When the producer starts, the Event Log reports the attachment with the script name and process ID. If a C++ instrument is open when the server answers, the instrument stays on the screen. Click **Home** and then **Live Page** to see the session.

If the server refuses a replacement before the first session, the Event Log reports the failure once. Caliper App then tries to attach to the previous session again. If the session ends after attachment, its last frames stay on the live page.

The file of `CALIPER_RUN_LINK_FILE` is such a file. To type the link at a prompt instead, see [SSH Stream Attachment](../reference/cli.md#ssh-stream-attachment).

Both programs also take the link as an argument, `--url <link>`. Each user of the computer can read the arguments of a process, thus use this form only on a computer that you do not share.

The viewer subscribes to every view with its default data view. If the script stops or the connection drops, views keep their last rendered pixels and display a session-ended status.

## Desktop MNIST Demo Over SSH

The Mac displays the bundled MNIST project. The Spark trains the model on CUDA and runs the instrument programs as CUDA kernels. The instruments send evaluation requests to the same model, even after the last step.

Use the same Caliper version on both computers. Install [the Linux CUDA producer](../introduction/installation.md#linux-cuda-producer) without `--demos mnist`. The wheel must include `caliper._producer`.

In a private terminal on the Spark, start the producer with the desktop demo settings. The private run directory holds the checkpoints and stream link. The pace gives you time to use the controls during the run.

```sh
(
  umask 077
  run=$(mktemp -d) || exit
  printf 'Run directory %s\n' "$run"
  export CALIPER_RUN_DIR="$run" CALIPER_RUN_ID=mnist CALIPER_RUN_LINK_FILE="$run/link.txt"
  "$HOME/.local/caliper-producer/share/caliper/venv/bin/python" -I -m caliper.examples.mnist \
    --mode app --device cuda --lr 0.1 --probe-every 2 --steps 400 --seed 1 --pace 0.12
)
```

Keep the producer terminal open. The producer writes its private HTTP link, with the right to control, to `link.txt` in the run directory and prints no link. In a second private terminal on the Spark, show this file with `cat`, and find the port in the link. On the Mac, replace both instances of `8765` with that port. Replace `ssh.example.invalid` with your SSH host. Keep the tunnel open.

```sh
ssh -N -o ExitOnForwardFailure=yes -L 127.0.0.1:8765:127.0.0.1:8765 ssh.example.invalid
```

In another Mac terminal, enter this block in zsh or Bash. Paste the full HTTP link at the hidden prompt.

```sh
(
  set +ax
  unset stream_link
  printf 'Stream link: '
  IFS= read -rs stream_link || exit
  printf '\n'
  builtin printf '%s\n' "$stream_link" | caliper --url -
)
```

On the Live page, select **Open MNIST Demo**. The button appears when the stream supplies the three Class Separation probes and permits evaluation and GPU programs. The app opens Class Separation without a local trainer. Use **Pause** and **Resume** to control the Spark. For a single step, pause the run and return to Home. Click **Live Page**, use **Step**, then select **Open MNIST Demo** again.

Select **Home**, then **Projects**. While the run is active, **Current Run** shows the remote status, checkpoint, and available batch metrics. Select **Reopen Instrument** or **Reopen Workspace** to return to the same instrument.

Select **Decision Boundary** to inspect a transition between digits. Start a scan in **Digit Occlusion** and **Spatial Robustness**. In **Stroke Evidence**, draw a digit or select a sample. The Spark evaluates your input at the current model step.

The producer holds the model at step 400 for further evaluation. Close the app, then press Control-C in the producer and tunnel terminals. Remove the private run directory when you no longer need its checkpoints.

## Hub Setup

The `caliper serve` command runs a standalone hub that holds sessions for multiple scripts at one address and outlives individual training runs ([Shot and Serve Commands](../reference/shot-and-serve-commands.md#caliper-serve)). Use a hub when several scripts stream concurrently, when a notebook kernel restarts often, or when you inspect runs after scripts exit.

```mermaid
flowchart LR
    s1["Script A"] -->|producer stream| hub["Hub"]
    s2["Script B"] -->|producer stream| hub
    hub -->|session list and views| v["Viewer"]
```

### Hub Startup

Start the hub on loopback port `7340` (or pass `--port <n>`, with `--port 0` for any free port):

```sh
caliper serve
```

To keep the same viewer URL, reuse the port and store the token in a mode `0600` file. Pass that file with `--token-file` instead of putting the secret in process arguments:

```sh
python3 -c "import secrets; print(secrets.token_urlsafe(24))" > ~/.caliper-hub-token
chmod 600 ~/.caliper-hub-token
caliper serve --token-file ~/.caliper-hub-token
```

To serve the Caliper Web page from the hub, pass `--assets` with the `_web` folder inside Caliper Py:

```sh
caliper serve --assets "$(python3 -c 'import caliper, os; print(os.path.join(os.path.dirname(caliper.__file__), "_web"))')"
```

At startup, the hub tries to write a mode `0600` hub file (`hub.json` in the app-data folder, or `$CALIPER_HUB_FILE`) with its address and control token. If the write fails, the hub prints a warning and continues, and `caliper.connect()` does not find it ([`caliper serve`](../reference/shot-and-serve-commands.md#caliper-serve)). The printed viewer link has a watch token, which gives only the [right to watch](#rights-of-a-link). Press `Ctrl-C` or send `SIGTERM` to shut the hub down cleanly and remove the hub file while connected scripts continue training.

### Producer Connection

In Python, call `caliper.connect()` to stream a script into the running hub:

```python
import caliper

hub = caliper.connect()
```

Without an argument, `caliper.connect()` reads `CALIPER_HUB_URL` and then the hub file. You can also pass the link `url` of the hub file explicitly. The hub refuses a producer on the printed viewer link, and `hub.stats()["error"]` then gives the reason. The call returns immediately and connects on a background thread through `caliper._netio` ([Native Modules](native-modules.md)). A script can run both `caliper.serve()` and `caliper.connect()` at once. Use `hub.close()` to drain the hub connection or `hub.abort()` to end it without a write wait. Both calls keep the local listener open.

If the hub restarts or drops the socket, the native sender reconnects with backoff from 0.5 seconds up to 30 seconds. It resumes its session using the same session ID, PID, and start time. If another script proposes an active ID, the hub appends `-2`, `-3`, and so on. If a new script proposes the ID of an ended session, the hub replaces the ended session and moves attached viewers to the new run.

### Retained Sessions and State

A producer BYE states the end of the session. Without BYE, a viewer with `session_ends` sees `lost` until the producer reconnects. A viewer without this capability sees `ended` in both cases. The hub retains the session for 24 hours (up to 32 ended sessions). Late viewers receive retained series curves (up to `1,048,576` values per series) and the latest snapshot of each watched data view (up to 64 idle data views). The hub also keeps the latest scene state, controls, and selections. An unwatched data view cannot compute after exit, so the hub returns the last watched data view or `unknown_view`.

All retained hub state shares a default budget of 2 percent of physical RAM with a 1 GiB floor (`CALIPER_HUB_RETAINED_BYTES` overrides it). Over budget, the hub evicts oldest ended sessions first, then least-recently-used idle data views, then cached scene states. If live sessions fill the budget, series stop growth and keep at least 4,096 newest values per view.

### Controls and Selections

Hub control forwarding is disabled by default. Without `--allow-control` the hub advertises read-only access. It permits supported read-only interpretation requests and refuses attempts to change the run. Start the hub with `--allow-control` to enable pause, step, parameters, actions, and interventions through the hub:

```sh
caliper serve --allow-control
```

A script that calls `caliper.serve(control=False)` refuses control also through this hub, and its viewers show the controls as off. The printed viewer link still only watches. Open the link `url` of the hub file to control a script. In Caliper App, paste that link into **Sessions** or send it to [`caliper --url -`](#stream-attachment).

The hub rewrites request IDs per viewer and routes every `CONTROL_REPLY` back to the caller. It answers locally with `not_attached`, `unsupported` (ended or non-control session), or `timeout` (1 minute for controls, 10 minutes for actions). It returns `limit` past 64 waiting requests per viewer or 1,024 per session.

Linked selections need no extra flag because selecting does not mutate training state. Viewer select events reach the script and broadcast to every `selection`-capable viewer with or without `--allow-control`.

### Resource Limits

<!-- BEGIN checked registry budgets hub_*_budget hub_series_retained_ring hub_ended_* wire_max_subscriptions wire_max_item_spaces hub_max_* -->
| Limit | Value | Beyond Limit |
|---|---|---|
| Memory budget for retained snapshots, series, scenes, and resources in the hub. | 2 percent of physical RAM, floor 1 GiB (CALIPER_HUB_RETAINED_BYTES) | The hub uses the eviction order above. |
| Outbound send queue byte budget for one peer connection on the hub. | 0.5 percent of physical RAM, floor 160 MiB (CALIPER_HUB_QUEUE_BYTES) | Backpressure on data and state, close code 1008 on request floods |
| Per-series circular history target inside the hub before retained memory eviction. | 1048576 | The hub drops the oldest values in each view. |
| Retention period in milliseconds for an ended session inside the hub. | 86400000 | The hub removes the session after 24 hours. |
| Maximum concurrent view subscriptions allowed on one wire connection. | 256 | The viewer or script receives `VIEW_REPLY limit`. |
| Maximum linked-selection item spaces declared by one session. | 16 | The hub drops extra spaces. |
| Maximum concurrent viewer WebSocket connections served by one hub. | 256 | `ERROR limit`, close code 4005 |
| Maximum concurrent live producer sessions accepted by one hub. | 64 | `ERROR limit`, close code 4005 |
| Maximum ended sessions kept for inspection in one hub. | 32 | The hub evicts the oldest session. |
| Maximum unwatched data-view channels retained per session in the hub. | 64 | The hub evicts the least recently used data view. |
| Maximum total TCP sockets accepted by one hub, with plain HTTP doors counted. | 512 | Immediate close |
| Maximum in-flight CONTROL requests that one viewer connection may hold in the hub. | 64 | `CONTROL_REPLY limit` |
| Maximum routed control requests tracked concurrently per session in the hub. | 1024 | `CONTROL_REPLY limit` |
<!-- END checked registry budgets hub_*_budget hub_series_retained_ring hub_ended_* wire_max_subscriptions wire_max_item_spaces hub_max_* -->

Slow viewers do not disconnect with close code 1008 when producer data or state exceeds socket throughput. Snapshots, scene batches, resources, controls, selections, view lists, program states, and session lists coalesce or wait until the socket drains. Series subscriptions advance from retained rings. When a producer send queue fills, the hub returns a limit error to the viewer instead of a producer disconnect. Close code 1008 applies only when a peer floods inbound requests or pings and does not read replies.

### Wire-Level Flow Control

Caliper Net wire protocol 3.2 handles backpressure locally through socket drain waits, latest-wins state updates, and retained rings. The protocol has no wire-level flow control. A viewer grants no credits to a subscription, and a producer does not pause for a slow subscriber. No message reports rate limits or coalesced frame counts to the viewer.

## Troubleshooting and Security

<!-- by hand: No declaration maps the symptoms to their causes and remedies. -->
| Symptom | Cause | Remedy |
|---|---|---|
| The Event Log says refused, nothing listens | No server binds that port | Verify the port in the printed link |
| The Event Log says refused, HTTP 403 | The token, host or origin failed a check | Check the current link and the allowed host and origin |
| `caliper-viewer` exits with status 2 | Connection or session attach failed | Verify URL, token, and `&session=` value |
| The run controls are disabled | The link gives the right to watch | Attach from **Sessions**, or use the link in the [stream file](#rights-of-a-link) or in the hub file |
| Link rejected | Host is not `127.0.0.1` or `localhost` | Use a loopback address |
| `caliper.connect()` finds no file at the path of the hub file | No hub runs, or the hub runs and could not write the file | Start `caliper serve`, or pass the address with the token from your `--token-file` ([`caliper serve`](../reference/shot-and-serve-commands.md#caliper-serve)) |
| `caliper.connect()` needs the native sender `caliper._netio` | The native sender is not built | Build it ([Setup and Build](../development/setup-and-build.md)) |

Every server and hub listens only on `127.0.0.1`, verifies `Host` and `Origin` headers, and requires an access token on WebSocket upgrades. Treat each link as a private secret. A local client with a printed link can read the views of the script. A client with the control link of a script, or with the control token of a hub that has `--allow-control`, can pause scripts, change registered parameters and start registered actions.

---
kind: procedure
---

# Hub Streams

`caliper serve` runs a standalone [Caliper Net](../reference/wire-protocol.md) hub for multiple training scripts. It relays streams to Caliper JS, notebook widgets, Caliper Viewer, and Caliper App. Because the hub runs in its own process, browser tabs stay open while scripts start, restart, or finish.

```mermaid
flowchart LR
    s1["Training Script A"] -->|caliper.connect| hub["caliper serve --assets"]
    s2["Training Script B"] -->|caliper.connect| hub
    hub -->|HTTP assets and /v3/stream| tab1["Caliper Web Tab"]
    hub -->|WebSocket /v3/stream| app["Caliper App"]
```

## Hub Startup with Browser Assets

`caliper serve` listens on `127.0.0.1` port `7340` by default and needs no window or GPU. Pass `--assets` with the folder that holds `index.html`, `caliper-view.js`, and the optional WebAssembly views. The hub then serves the Caliper JS viewer page directly:

<!-- recipe -->
```sh
ASSETS=$(python3 -c 'import caliper, os; print(os.path.join(os.path.dirname(caliper.__file__), "_web"))')
caliper serve --assets "$ASSETS"
```

Without `--assets`, requests to `/` receive a short plain-text note that names `caliper/_web/` and the `--assets` option. All command-line options and hub file fields appear in [Shot and Serve Commands](../reference/shot-and-serve-commands.md#caliper-serve).

To keep one browser URL across hub restarts, write a 22-to-128 character token into a mode `0600` file. Then pass that file with `--token-file`. Pass `--allow-control` to let a browser with the link `url` of the hub file pause, step, edit parameters, and invoke registered actions:

<!-- recipe -->
```sh
python3 -c "import secrets; print(secrets.token_urlsafe(24))" > ~/.caliper-hub-token
chmod 600 ~/.caliper-hub-token
caliper serve --port 7340 --token-file ~/.caliper-hub-token --assets "$ASSETS" --allow-control
```

The hub prints its address and tries to write `hub.json` (mode `0600`) in the app-data folder, or at `$CALIPER_HUB_FILE` when set. With `--token-file`, the browser URL is only in that file, as `url`:

<!-- output: caliper serve with --token-file. -->
```text
viewers   http://127.0.0.1:7340/ (the link is url in <hub file>)
producers ws://127.0.0.1:7340/v3/stream (address and token in <hub file>)
```

If the write fails, the hub prints a warning and continues, and these lines do not name the hub file. [`caliper serve`](../reference/shot-and-serve-commands.md#caliper-serve) describes the effect on producers and viewers.

## Producer Connection and Session Selection

From any Python training script on the same machine, call `caliper.connect()` with no arguments. It reads `CALIPER_HUB_URL` first and then `hub.json`, then connects on a background thread through `caliper._netio`:

```python
--8<-- "examples/python/hub_streaming.py:script"
```

Open a viewer link (`http://127.0.0.1:7340/?token=<token>`) in a browser. Without `--token-file`, the hub prints a link that gives the [right to watch](../python/stream-links.md#rights-of-a-link). The link `url` in the hub file can also control the scripts when the hub has `--allow-control`. When the hub holds one live session, the viewer page attaches to it automatically. When multiple scripts connect at once, append `&session=<session-id>` to the page URL or to `src` to pick one session.

If a script states its end, the hub retains that session in state `ended` for 24 hours (up to 32 ended sessions). A script that goes away without a stated end gets the state `lost` and the same retention. Browser viewers keep their last drawn views. New tabs still inspect retained series curves (up to `1,048,576` values per series) and the latest watched data views. See [Network Streams](../python/stream-links.md#hub-setup) for memory budgets, eviction order, and backpressure rules.

If the viewer loses its connection to the hub, the page shows `reconnecting`.
Select **Retry** to cancel the automatic reconnect timer and open a new connection immediately.

## Remote Hub Tunnels

To watch a remote Linux machine with CUDA or NVIDIA GB10, start `caliper serve` on that remote machine. Connect training scripts on that machine with `caliper.connect()`, or serve one script directly with `caliper.serve()`. Because both bind only to `127.0.0.1`, forward the hub port to your local machine with SSH:

<!-- recipe -->
```sh
ssh -L 7340:127.0.0.1:7340 <user>@<host>
```

Use `<port>:127.0.0.1:<port>` when the remote hub or `caliper.serve()` listens on a different port. Then open the viewer link `http://127.0.0.1:<port>/?token=<token>` in Caliper Web inside your local browser. The browser reaches the remote hub through local loopback, so every `Host` and `Origin` rule passes unchanged. SSH encrypts all stream traffic between both machines while the hub remains closed to external network connections.

## Static File and Origin Rules

`caliper serve` serves both static browser assets and the `/v3/stream` WebSocket through the same loopback HTTP door (`src/protocol/net/http_door.h`). Every request follows these checks:

- The server binds to `127.0.0.1`. It compares `Host` with `127.0.0.1:<port>` and `localhost:<port>` without regard to letter case. Only a server on port 80 accepts a host without a port. Other values cause HTTP 403.
- Static files accept `GET` requests without a token and return `Cache-Control: no-store` and `X-Content-Type-Options: nosniff`. They use fixed content types (`application/wasm` for `.wasm`, `text/javascript; charset=utf-8` for `.js`).
- When the server returns a static file for a request with an accepted `Origin`, it includes `Access-Control-Allow-Origin` for that origin and `Vary: Origin`.
- Relative paths that leave `--assets`, hidden dotfiles, and symbolic links outside `--assets` return HTTP 404.

## Blueprint Viewing Through Caliper App

Caliper Web also renders saved blueprint instruments directly from an active Caliper App instance through [Caliper API](../agents/http-api.md#get-v0blueprint). Start the app with `caliper --api` to receive a read-only viewer link:

<!-- output: Caliper App HTTP startup with --api. -->
```text
http://127.0.0.1:7341/v0/blueprint?token=<viewer token>&instrument=<id>
```

The page uses the app blueprint runtime compiled to WebAssembly to draw the instrument on one WebGPU canvas. It reads the page through `page.snapshot`. The viewer token permits only the [commands that read the page](../reference/mcp-commands.md#command-callers). On this link, local picks and other local changes do not change the app session. **Open in browser** in the page bar opens a link with a single-use launch code. The page exchanges that code for a [browser session](../agents/http-api.md#browser-session). That page has a tab for each instrument of the project, and its controls act on the app session.

On a page with audio, Play holds the current step. If a newer live step arrives, the same clip continues to play.
Pause holds the playhead at its current position. Select a different step to stop playback and reset the playhead.

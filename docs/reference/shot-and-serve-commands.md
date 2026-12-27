---
kind: reference
---

# Shot and Serve Commands

This page describes two Caliper CLI subcommands. `caliper shot` writes a PNG of an instrument page, and `caliper serve` runs the Caliper Net hub.

## `caliper shot`

`shot` draws the Caliper App page for one instrument without a window and writes the last frame as a PNG. The page has a page bar and a status bar. A strip above the status bar shows the jobs tray while a job runs or a failure stays on record.

For a library instrument, `CALIPER_CHROMELESS=1` hides both bars and the strip. The dock space fills the area they leave, and each window docks by role. This setting has no effect on a blueprint page.

The strip appears after half a second of job activity. At 60 frames per second, allow more than 30 frames for a job that starts at launch.

`shot` finds the instrument in [the search order](cli.md#search-order), with the `--instruments` folders first. It launches a library instrument in process, draws the frames at about 60 a second, and writes the last one:

```text
caliper shot --instruments build --launch com.example.my-viewer --out page.png
wrote /home/me/my-viewer/page.png: com.example.my-viewer at 1600x1000 after 60 frames
```

<!-- BEGIN checked cli options shot -->
| Option | Meaning |
|---|---|
| `--instruments <dir>` | Add a development folder to the [search order](cli.md#search-order). You can give this option more than once. |
| `--launch <id>` | The manifest id of the instrument to launch, blueprint-based instruments included, or the workspace id of an instrument that a command script saves in the same run ([Blueprint Page](../builder/workspace.md#blueprint-page)). Required (omitting the value prints `--launch needs an instrument id`). |
| `--size <W>x<H>` | The size of the image in pixels, each side from 1 to 16384. The default is `1600x1000`. |
| `--frames <N>` | The number of frames drawn, from 1 to 100000. The image is the last one. The default is 60, one second. |
| `--out <file.png>` | The image to write. Its folder must exist, and a file already there is replaced. Required. |
| `--api` | Serve [Caliper API](cli.md#caliper-api) while `shot` draws the frames. |
| `--api-port <n>` | Select the port for Caliper API. |
| `--api-token-file <file>` | Read the access token for Caliper API from a file. |
| `--allow-control` | Enable viewer controls for [Caliper API](cli.md#caliper-api). |
| `--workspace <dir>` | Select the [workspace](cli.md#workspace) for the builder. |
<!-- END checked cli options shot -->

Only `shot` takes `--launch`, `--size`, `--frames`, and `--out`. You can give each of these options once. Supply the value as the next argument or after `=`, as in `--size=800x500`. The options `--api-port`, `--api-token-file`, and `--allow-control` require `--api` with `shot`.

The page is drawn at a scale of 1, so a 1600x1000 image shows what a window of 1600 by 1000 points shows on a display without scaling. The image is opaque. As in the app, an instrument's windows do not appear in the first frame and are docked in place from the second. Give enough frames for the instrument to load what it shows.

Nothing appears on screen. `shot` draws into the renderer's offscreen canvas and reads the frame back from it. The Caliper C++ view part uses the same canvas in `CALIPER_CANVAS_OFFSCREEN` mode. The command creates no window. On macOS the process has no Dock icon and no menu bar.

The offscreen canvas needs Metal on macOS or Vulkan on Windows or Linux. There is no fallback renderer. If the renderer cannot start or you set `CALIPER_RENDERER=gl`, `shot` prints `caliper: shot cannot draw offscreen: ` and the reason. It then exits with 1.

On Linux, the startup message ends after the reason. On macOS and Windows, it includes a notice about the lack of a fallback renderer. See [Renderer Refusals](refusal-messages.md#renderer-refusals).

`shot` never reads or writes the saved window layout, `imgui.ini`. Every image thus shows the layout of a first run, with each window where its dock role puts it. `CALIPER_DATA_DIR` decides where the stores and the instrument's data folder go:

- When `CALIPER_DATA_DIR` is set and not empty, the stores and the instrument's data folder `data/<id>/` are in that folder, as they are for the app. An image can thus show data that the instrument saved there.
- When it is not set, `shot` creates a temporary folder under the system's temporary folder (`TMPDIR` on macOS and Linux, `TMP` or `TEMP` on Windows) and uses it as the app-data folder. It removes the folder before it exits. The instrument starts with an empty data folder, and `shot` writes nothing in the real app-data folder.

In both cases `shot` searches the user instruments folder, as the app does, and only reads it. Use `--workspace` or `CALIPER_WORKSPACE` to select the [workspace](cli.md#workspace). The default is `workspace/` in the app-data folder.

A blueprint instrument, a command script or a Caliper API command can open the workspace. On the second frame, the session also tries to open the workspace if you selected it explicitly. The same rule applies if `<workspace>/session/state.json` is a regular file.

The session's `capture.frame` reads the canvas back at the end of the next frame. `shot` loads the display face only when `CALIPER_DISPLAY_FONT` names it, because only the landing screen's wordmark uses it.

For an instrument written as a blueprint, `shot` draws the blueprint page. The instrument is one of these:

- A blueprint-based instrument that the search finds by its manifest id, such as `local.run42-dashboard`.
- The workspace's instrument of that id, when no search folder has an instrument with the id and the id is a workspace instrument id (a lowercase letter, then up to 63 lowercase letters, digits, `_` and `-`, with no dots).

Once the workspace is open and any command script finishes, `shot` opens the instrument. It uses `instrument.open` for a workspace instrument and the file path otherwise. Then it draws at least 10 more frames to fit the plots to their data, and writes the last frame. Thus a command script can build and save the instrument in the same run. When the workspace lacks that instrument, `shot` exits with 1. Any `instrument.open` from the command script or the HTTP interface switches `shot` to the blueprint page from then on.

```text
CALIPER_COMMAND_SCRIPT=build.jsonl caliper shot --workspace ws --launch run42-dashboard --size 2560x1440 --out board.png
wrote /home/me/board.png: Run 42 at 2560x1440 after 60 frames
```

For a library instrument, the `shot` process calls `initialize` and `frame` and runs the jobs that the instrument starts. The app can run it in a child process. Its own environment variables apply as usual. Leave them unset for an image of the instrument's first state.

`shot` exits with 0 when it has written the image, and with 2 for a wrong command line. It exits with 1 in these cases:

- No folder holds an instrument with the id: `caliper: no instrument with the id <id> in the search folders (caliper list shows them)`. For an id written as a workspace instrument id, the message is `caliper: no instrument with the id <id> in the search folders or the workspace (<code>: <reason>)`.
- The instrument cannot be launched, with its status from `caliper list`: `caliper: <id> cannot be launched (REFUSED): <reason>`.
- Its `on_init` fails or it faults while launching: `caliper: <id> failed to launch: <reason>`.
- It faults in a frame and is quarantined: `caliper: <id> was quarantined: <reason>`.
- The renderer cannot draw offscreen, as described above.
- Caliper API fails to start (`caliper: cannot start Caliper API: <reason>`).
- The workspace fails to open for a blueprint instrument (`caliper: cannot open the workspace for <id>: <reason>`).
- The command cannot create the temporary data folder (`caliper: cannot create a temporary data folder for the shot`).
- The renderer cannot read back the last frame (`caliper: could not read the frame back from the <renderer> renderer`).
- The image's folder does not exist, or the image cannot be written: `caliper: cannot write <file>: <reason>`.

`shot` checks the output path and its parent folder first. If `CALIPER_DATA_DIR` is empty or unset, `shot` creates its temporary data folder before it searches for the instrument. It tries to remove that folder even on an early exit.

If the search finds no match for a workspace ID, `shot` checks the workspace after the renderer starts and any command script ends.

## `caliper serve`

Runs the [Caliper Net](wire-protocol.md) hub. Producers, such as training scripts, connect to the hub and each becomes a session. Viewers (Caliper JS, the notebook widget, and Caliper App) connect to it, list the sessions, and attach to one. The hub needs no window, renderer, or GPU, and listens on 127.0.0.1 only. [Hub Setup](../python/stream-links.md#hub-setup) explains how to use it, what it keeps, and its limits.

<!-- BEGIN checked cli options serve -->
| Option | Meaning |
|---|---|
| `--port <n>` | The port to listen on, 0 to 65535. The default is 7340. 0 takes any free port. |
| `--token-file <file>` | Read the session token from the first line of `<file>` instead of making a random one. The token must be 22 to 128 characters of `A-Z`, `a-z`, `0-9`, `_` and `-`. On macOS and Linux, the file must not be readable or writable by other users (`chmod 600`). |
| `--assets <dir>` | Serve the browser page and its files from `<dir>`, such as `caliper/_web/` in Caliper Py. Without it, `/` answers with a short note on the page location. |
| `--allow-control` | Forward viewer controls from [the wire protocol](run-control-messages.md#hub-forwarding) version 3.1 to the session script: pause, resume, step, parameter updates, and registered actions. This option is off by default. Without it, the hub still allows `feature.*`, `trace.read`, `trace.status` and `run.eval` interpretation requests. It refuses other controls with `forbidden`. |
<!-- END checked cli options serve -->

The options with a value also take the form `--port=<n>`. They apply only to `serve`, except `--allow-control`, which takes no value and also applies with `--api` (see [Caliper API](cli.md#caliper-api)). The token is never given on the command line, where other users could read it from the process list. Without `--token-file`, the hub makes a random token of 32 characters (24 random bytes) for this run.

`serve` prints the viewer link and the producer address. Then it prints one line for each session that starts, resumes, ends or is forgotten:

```text
viewers   http://127.0.0.1:7340/?token=<token>
producers ws://127.0.0.1:7340/v3/stream (address and token in <hub file>)
controls are not forwarded; start with --allow-control to allow them
stop with Ctrl-C
session clp-41222-9f03ab started (train.py, pid 41222)
```

If the name of a script holds the token of the hub, the line reads `session change (private)`.

With `--assets <dir>`, the startup output includes `serving the viewer page from <dir>`. When a known peer disconnects, the hub prints `connection <id> closed: role=<role> code=<code> local=<true|false>`. For a local handshake or pong timeout, the hub adds the reason to that line.

With `--token-file`, no token goes to standard output. The `viewers` line then gives the address and names the hub file, which holds the viewer link:

```text
viewers   http://127.0.0.1:7340/ (the link is url in <hub file>)
```

If the hub cannot write the hub file, the `viewers` line ends with `(the token is in <token file>)`.

The **hub file** tells producers on the same machine where the hub is. It is `hub.json` in the app-data folder, or the path in `CALIPER_HUB_FILE` when that is set and not empty. The hub tries to write the file at startup. On macOS and Linux, it requests mode `0600` to restrict access to the owner. On Windows, it uses the default file permissions. If the write fails, the hub prints a warning and continues. At shutdown, it tries to remove the file only if the contents still match. It holds one JSON object:

<!-- by hand: The hub writes each key in code and has no declaration for the file format. -->
| Key | Value |
|---|---|
| `version` | 1 |
| `pid` | The hub's process id |
| `port` | The port it listens on |
| `token` | The session token |
| `stream_url` | `ws://127.0.0.1:<port>/v3/stream`, without the token |
| `url` | The viewer link, with the token |

SIGINT (Ctrl-C) or SIGTERM stops the hub. The hub sends BYE `shutdown` on every connection, closes them with code 1001, removes the hub file, prints `hub stopped` and exits with 0. It exits with 1 when the port is taken, the token file cannot be used, or the `--assets` folder does not exist. When the default port is taken, another hub is probably running, so start this one with `--port`.

# Caliper API

Caliper API is the HTTP interface to Caliper App. It lists instruments, launches an instrument, accepts data streams over the [Caliper Net](../reference/wire-protocol.md), and returns captures of the frame the app draws. It also runs command layer operations for blueprints, loaders, and sources with undo, journaling, and approvals, and it serves Caliper Web for blueprint-based instruments. The HTTP interface listens on `127.0.0.1` only, and tokens protect every request. It stays off unless the app starts with `--api` or the [side chat or Open in browser starts it](#app-startup).

Frame capture works in Metal and Linux Vulkan app windows and in windowless mode, `caliper shot --api`. Command endpoints exist in the app, `caliper dev`, and `caliper shot` when built with `CALIPER_WITH_BUILDER`. A build without the builder answers 404 on them, and `caliper-mcp` reads that as an app without a command layer. That build also answers 404 on the [launch endpoint](#post-v0instrumentsidlaunch), because the launch is a command and that build shows no card. The Windows build refuses `--api`, as [Caliper CLI](../reference/cli.md#windows-limits) describes.

<!-- by hand: No route table declares the methods, paths and handlers together. -->
| Method and Path | Function |
|---|---|
| `GET /v0/info` | Host version, Instrument ABI epoch, services, and Caliper SDK version |
| `GET /v0/instruments` | Instruments that the app lists, matching `caliper list` |
| `POST /v0/instruments/{id}/launch` | Runs the command `app.launch` for that instrument |
| `GET /v0/capture.png` | Frame that the app draws, as a PNG |
| `GET /v3/stream` | WebSocket for the Caliper Net wire protocol, with the app as hub, at the protocol path |
| `GET /v0/stream` | Same WebSocket under the HTTP interface prefix |
| `GET /v0/commands` | Command layer descriptor table |
| `POST /v0/commands/{name}` | Runs one command with JSON body arguments and returns its result |
| `GET /v0/approvals/{id}` | Review and state of an approval |
| `GET /v0/blueprint` | Caliper Web page for blueprint-based instruments |
| `GET /v0/blueprint/{file}` | One of the three WebAssembly view files loaded by the browser page |
| `POST /v0/session` | The browser page exchanges the launch code of its link for the browser session token |
| `DELETE /v0/session` | The browser page ends its browser session when it closes |

## Startup

`--api` enables Caliper API for the app, `caliper dev`, and `caliper shot`. The environment variable `CALIPER_API=1` does the same. `--api-port <n>` sets the port, from 0 to 65535, and requires `--api`. Without it, the HTTP interface listens on port 7341, and 0 selects any free port. `--api-token-file <file>` gives the app your session token in a file ([Token File](#token-file)). [Caliper CLI](../reference/cli.md#caliper-api) lists the options.

<!-- recipe -->
```sh
caliper --api
caliper dev build --api --api-port 0
caliper shot --instruments build --launch com.example.my-viewer --out page.png --api
```

When the HTTP interface listens, the process prints the address and **your session token**. It also tries to write the address and a token for outside agents to the **connection file** (`api.json`):

<!-- output: Caliper App HTTP startup. -->
```text
[api] Caliper API on http://127.0.0.1:7341/v0 with the session token <token> (agents read <API file>, whose commands are reviewed)
[api] Instruments in a browser at http://127.0.0.1:7341/v0/blueprint?token=<viewer token>&instrument=<id>
```

The session token on the first line is yours. Its commands have origin `api`. The token permits blueprint edits without review and stream control when the app allows it. Other commands can still need [approval](#command-origin). The app writes this token to no file. A program that acts on your behalf reads it from this line, or from your token file, for example through `CALIPER_API_TOKEN` in [Worked Examples](#worked-examples). The second line gives the link for the [blueprint page](#get-v0blueprint) with the viewer token, which opens that page alone. A build without Caliper Web has no blueprint page, thus the process prints no second line.

**Outside agents.** An outside agent reads `api.json` through [Caliper MCP](mcp-server.md) (`caliper-mcp`) or directly. Its token runs commands as origin `mcp`. The agent mode and your rules determine when a command needs approval ([Command Origin](#command-origin)).

The connection file is `api.json` in the app-data folder ([Folders and Environment](../reference/folders-and-environment.md)). The process writes it with mode 0600, thus only its owner can read it. The process deletes it on exit, as `caliper serve` deletes its hub file. It holds one JSON object:

<!-- by hand: No connection file schema declares the keys and when the writer includes them. -->
| Key | Value |
|---|---|
| `version` | 1 |
| `mcp_connection` | `true` in `api.json`. The connection file of an agent session does not have this key |
| `pid` | Process id |
| `port` | Port that the HTTP interface listens on |
| `token` | Outside-agent token, not your session token. Commands run as `mcp` under review. Stream connections only watch |
| `url` | `http://127.0.0.1:<port>/v0` |
| `stream_url` | `ws://127.0.0.1:<port>/v3/stream`, without the token |
| `blueprint_url` | `http://127.0.0.1:<port>/v0/blueprint?token=<viewer token>`, the blueprint page. Add `&instrument=<id>` to open a saved instrument. A build without Caliper Web does not have this key |

Every token that the app makes is fresh for each run. Each such token has 32 characters from `A-Z`, `a-z`, `0-9`, `_`, and `-`, built from 24 random bytes. A session token from your [token file](#token-file) is the token that you wrote. If the port is busy, the app starts without the HTTP interface and reports the failure on standard error and in Activity, while `caliper shot` exits with 1. While the HTTP interface runs, the status bar on every page shows its address, such as `api 127.0.0.1:7341`.

### Connection File Failure

A failed write of `api.json` is not a startup failure. The process prints a warning on standard output, and the HTTP interface continues. The start line then names no connection file:

<!-- output: Caliper App at startup after a connection file write fails. -->
```text
[api] cannot write <API file>; outside agents cannot find the API
```

Your own token works at the printed address. But no file holds the token for outside agents, thus Caliper MCP cannot connect to this process. When no file exists at the path, its refusal `mcp.no_api_file` names both causes: Caliper API does not run, or it runs and could not write the file. If an older `api.json` stays in the folder, its address and token do not belong to this process. With a token file, the link for the blueprint page is in no file either, and the process prints no second line. Without a token file, the second line still gives the link.

To correct the failure, make the app-data folder writable or select another folder with `CALIPER_DATA_DIR`. Then start the process again. The program that reads the file needs the same `CALIPER_DATA_DIR`.

### Token File

Without `--api-token-file`, the app makes a new session token for each run and prints it on the start line. Thus the token goes into each log that keeps the output of the app. To keep the token out of the output, give it to the app in a file with `--api-token-file <file>`. The first line of the file holds the token, which has 22 to 128 characters of `A-Z`, `a-z`, `0-9`, `_`, and `-`. On macOS and Linux, the file must not be readable or writable by other users (`chmod 600`). These are the rules of `caliper serve --token-file` ([`caliper serve`](../reference/shot-and-serve-commands.md#caliper-serve)).

<!-- recipe -->
```sh
(umask 077 && python3 -c "import secrets; print(secrets.token_urlsafe(16))" > api-token)
caliper --api --api-token-file api-token
```

A relative `<file>` starts from the working folder of the command. The app reads the token at startup and never prints it. With this option, no token goes to standard output. The first line names the file by its absolute path, and the second line names the connection file, which holds the link:

<!-- output: Caliper App HTTP startup with --api-token-file. -->
```text
[api] Caliper API on http://127.0.0.1:7341/v0 with the session token from <file> (agents read <API file>, whose commands are reviewed)
[api] Instruments in a browser: the link is blueprint_url in <API file>
```

The option requires `--api`. If the file is missing, holds no valid token, or other users can read it, the app starts without the HTTP interface. It then writes the reason to standard error and to Activity, as for a busy port, and `caliper shot` exits with 1. The app still makes a new viewer token for `blueprint_url` in each run.

Do not give the same file to `--api-token-file` and to `caliper serve --token-file`. `caliper serve` writes its token to `hub.json`, which producers read.

### App Startup

Two features in the app start Caliper API when the app started without `--api`. The first is the [Side Chat](side-chat.md). The second is **Open in browser** on the blueprint page ([Builder Pane](../builder/builder-pane.md#browser-preview)), which opens a saved instrument in Caliper Web. In both cases, the HTTP interface follows `--api` rules on a free port, and no setting changes its address or port. The app reports startup in Activity and on standard error. On standard output, it prints the address and the name of the connection file, and no token. An HTTP interface started with `--api` stays untouched, and neither feature starts a second server or stops it.

**Side chat startup.** The side chat starts the HTTP interface on your first message. The chat agent does not read `api.json`. Each agent session receives its own connection file, `api-agent-<pid>-<n>.json` in the app-data folder, with mode 0600. Its token runs commands as origin `agent`, thus in Ask mode blueprint edits wait for your review. The app revokes that token and removes the file when the session ends. The Caliper AI sidecar receives its own connection file in the same way. When the chat agent ends or does not start, the side chat stops the HTTP interface it started and removes the connection file. If Open in browser issued a link from that instance, the HTTP interface stays active until the app quits.

**Open in browser startup.** The button starts the HTTP interface if it is off. Then it opens the instrument link in the default browser:

<!-- output: Caliper App Open in browser. -->
```text
http://127.0.0.1:<port>/v0/blueprint?token=<launch code>&instrument=<id>
```

When the app runs with `CALIPER_AUDIO=1`, the link ends with `&audio=1`, and the page can play the sound of the instrument.

The link carries a single-use launch code, never your session token, the token from `api.json` or the viewer token. The page exchanges the code once for the [browser session](#browser-session), which acts as you do in the app. Before starting the HTTP interface, the app refuses in a build without Caliper Web or the WebAssembly views, and for an invalid workspace instrument id. A valid id starts with a lowercase letter followed by at most 63 lowercase letters, digits, `_`, or `-`. If the browser fails to launch, the code ends at once, and an HTTP interface started only for this request stops again.

The code is dead after its exchange, after 60 seconds, and when a new link replaces it. The app hands the link to the browser in its own process through Launch Services, thus the code is on no command line that other programs can read. Open in browser runs on macOS only, because the other systems open a link from a command line. A program on this machine that reads the link before the page uses it, for example from a browser history, can exchange the code first. Your page then exchanges the same code a second time, which the app refuses, and that second exchange ends the session that the first one opened. Your page shows Access refused. After the exchange or the 60 seconds, the link opens nothing.

An HTTP interface started for Open in browser stays active until the app quits, because an open browser page continues to read data.

A hidden app opens no browser. A test supplies `CALIPER_TEST_OPEN_URL`, a file where the app appends the link instead ([Host Variables](../reference/folders-and-environment.md#host-variables)). Without it, a hidden app refuses and starts no HTTP interface.

## Windowless Mode

`caliper shot` draws an instrument page into an offscreen canvas with nothing on screen ([`caliper shot`](../reference/shot-and-serve-commands.md#caliper-shot)). With `--api`, it serves Caliper API while it draws frames, acting as the app without a window. `--frames` sets the run length, and SIGINT (Ctrl-C) or SIGTERM ends frames early. It then writes its image, stops the HTTP interface, removes `api.json`, and exits with 0. A capture reads the offscreen canvas at the end of a frame.

## Security

Every request passes the same checks as the stream ([Upgrade Request](../reference/wire-protocol.md#upgrade-request)):

- The server listens on `127.0.0.1` only.
- The `Host` header must be `127.0.0.1:<port>` or `localhost:<port>` with the server port. The HTTP interface refuses anything else with 403 to block DNS rebinding.
- An `Origin` header, when present, must match an origin the protocol accepts: `null`, an `http` or `https` origin on `127.0.0.1`, `localhost`, or `[::1]`, or `vscode-webview://`. The HTTP interface refuses any other origin with 403.
- Every request must carry a valid token: your session token, the token from `api.json`, an agent token, or (for the blueprint page) the viewer token or a token of the [browser session](#browser-session).

A request sends its token in an `Authorization: Bearer <token>` header. A `GET` request may pass it as the query parameter `token` instead, which WebSocket clients and browser links use. A `POST` request accepts only the header, thus state-changing requests never place a token in the URL. The server compares the token in constant time against every active token. It refuses a missing, wrong, or revoked token with 401 and `WWW-Authenticate: Bearer`. On the stream it answers 403 as the wire protocol specifies, and the viewer token never opens the stream.

The HTTP interface serves no arbitrary file named by a request. It serves the built-in blueprint page and the three fixed view files, and it runs no arbitrary code. Command layer operations edit blueprints, loaders, and sources as data. A command that deletes or overwrites saved data waits for approval in the app unless a [mode or a rule](#command-origin) permits it. A command that starts code, such as a Python loader, a run or the library of an instrument, waits unless the mode of its agent is Allow all. You decide an approval in the app. A [browser session](#browser-session) token can call `approval.decide` for an eligible run start. The instrument page does not send that command. Every other token is refused `approval.decide`, and `run.fork` refuses every call.

Only `POST /v0/commands/{name}` accepts a body, and the HTTP interface refuses any other request with a body with 413. Launch accepts only an instrument id listed by the app loader. A command request takes only its path, body, token origin, and the headers in the [command request](#post-v0commandsname). No other header reaches the command layer or journal. The server logs no token, and the start line shows your session token only when the app made it ([Token File](#token-file)). Every response sends `Cache-Control: no-store` and `X-Content-Type-Options: nosniff`. Only the MCP connection stays open after its response.

**Viewer token.** A request with the viewer token may only call `GET /v0/blueprint`, `GET` the three view files, `GET /v0/audio`, `GET /v0/capture.png`, the exchange of a [browser session](#browser-session) link, and `POST /v0/commands/{name}` for the commands that [Command Callers](../reference/mcp-commands.md#command-callers) lists. The viewer must specify a job ID for `events.wait`. It can read only the events of an `instrument.list` job from the viewer origin. The HTTP interface refuses every other route with 403, stream routes included. Its commands run from origin `viewer`, and the server refuses any `X-Caliper-Origin` other than `viewer` with 400. The command layer runs only read-only commands from that origin and refuses others with `command.not_allowed`.

### Browser Session

The browser session has three tokens, and the app holds one browser session at most:

- The launch code of the Open in browser link opens `GET /v0/blueprint`, which does not use it up, and `POST /v0/session`, which uses it up.
- The browser session token runs from origin `ui`, as the app's own UI does. It comes only in the `Authorization` header. Thus the page keeps it in its memory and never puts it in an address. It runs only the commands of the app's own instrument page, project tabs and review cards, and the run commands. It also reads `GET /v0/approvals/{id}`, `GET /v0/audio`, `GET /v0/capture.png` and the page, and it ends its session with `DELETE /v0/session`.
- The asset token opens only the three view files, in the query of their addresses.

Every other route and command is refused with 403, and the stream refuses all three tokens. When a request with one of them carries an `Origin` header, it must be the server itself (`http://127.0.0.1:<port>` or `http://localhost:<port>`), not another loopback page. The session ends, and its tokens answer 401 on every route at once, in these cases:

- You open a new link with Open in browser.
- You quit the app.
- The page unloads for good, a reload included, and sends `DELETE /v0/session`. A page that the browser keeps in its back-forward cache keeps the session.
- The code of its link comes to `POST /v0/session` a second time within the code's 60 seconds. After that time, the code is only refused, thus an old link in a browser history ends no session.

A command that waited for the frame thread when the session ended is refused with 401. A page that vanishes without an unload keeps the session until one of the other cases, but its token was in that page's memory only. After a reload, the address of the page holds no token. The page then shows Access refused, and it says to open the page again with Open in browser. The app has no control that takes the page back from the browser.

The browser session token runs the commands that match what the app's own UI writes or reads. [Command Callers](../reference/mcp-commands.md#command-callers) lists them from the command table.

The app window and the browser session submit `app.detach` to release the live attachment.
The optional `attachment` argument is the ID from the `app` event.
If the attachment changed or no script is attached, the command returns `run.not_attached`.
On success the result is `{"detached":true,"end":"normal"}`.
The script continues and its history stays available.
The viewer token and agent clients cannot detach.

The browser session has two more commands for the tab row, and the viewer token and agent clients have neither of them. `app.open_tab` does what a press on the tab of an instrument in the app window does. If the open instrument has unsaved changes, the app asks the person about them before it opens the other one. Both windows show the question from the field `save` of [`page.snapshot`](#page-snapshot). `app.decide_save` answers the question with `save`, `dont_save` or `cancel`. It takes the identity of the question, thus a late answer changes nothing. `instrument.open` asks no question.

A request to start a run from a browser session returns an approval ID and opens a card in the app and in the page. **Run** and **Run Again** in the page bar of the page send this request with the script and the arguments of the field `run` of [`page.snapshot`](#page-snapshot). The field `approvals` gives the page the waiting cards of its own session, and the field `decided` gives their results. The page sends the decision with `approval.decide`. A control for the attached script can send `run.set_param`, `run.action` or `run.pause`. Each command includes the context of the control. The page sends the commands in order and shows the reason for a refusal. The session token can approve the card only when the same session requested the start. The Runs panel is hidden. `run.fork` refuses and shows no card. Other cards wait for you in the app. The browser session cannot edit a blueprint or a saved instrument. It cannot write files or workspace data, or run a loader, intervention, or trace.

### Command Origin

The origin of a command decides what the app reviews. The server derives origin from the request token, never from a header:

<!-- by hand: No declaration maps each token to its origin, review rules and stream access. -->
| Token | Location | Origin | Review | Stream Access |
|---|---|---|---|---|
| Your session token | Start line, or your [token file](#token-file) | `api` | None for blueprint edits. A run start, a run of a Python loader, the start of an instrument library and a command that deletes or overwrites saved data answer `command.needs_approval` at once | Watches, streams runs in, and controls runs when allowed |
| Token in `api.json` | `api.json` | `mcp` | In Ask mode, blueprint edits, changes to a run, commands that start code and commands that delete or overwrite saved data need review | Watches only |
| Agent session token | `api-agent-<pid>-<n>.json` | `agent` | Same as `mcp` | Watches only |
| Viewer token | Blueprint page link | `viewer` | Reads only | Refused |
| Browser session token | Memory of the browser page | `ui` | None, as for the app's own UI. A run start waits for a card, and `run.fork` refuses | Refused |

The HTTP interface ignores `X-Caliper-Origin` for every token except the viewer token, thus no client can spoof an origin.

**Agent permissions.** The chat agent and clients that use `api.json` each have a mode set in the app:

- Ask: the default review rules above.
- Accept edits: edits of the open blueprint apply at once while staying journaled and undoable.
- Read only permits reads, dry runs of blueprint edits, preview edits and withdrawal of your own approval request. Other changes return `command.denied` with an explanation.
- Allow all: commands that would wait for an approval card run at once. A copy, a rename, a removal or an overwrite of a saved instrument and the replacement of a blueprint with unsaved changes still wait for your card. The app saves the mode until you choose another.

Modes do not govern Caliper AI in its widget role, your session token, or the viewer token. No endpoint and no command sets a mode or rule, and no command that is open to agents reads one. No saved rule lets a Python loader, a managed run or the library of an instrument start. No mode and no rule enables `run.fork`, because Caliper [cannot fork a run](managed-runs.md#fork).

## Endpoints

### `GET /v0/info`

Returns what `caliper info` prints as JSON. `version` gives the Caliper version. `host` gives the app's host compatibility version, which `[compat].min_host` checks. `sdk`, `libtorch`, and `ui_stack` are `null` when unknown or absent.

<!-- output: GET /v0/info -->
```json
{"abi_epoch":4,"host":"0.6.0","libtorch":"2.5.1","sdk":"0.3.0","services":["caliper.artifacts.v1","caliper.data.v1","caliper.log.v1","caliper.ui.v1"],"ui_stack":"03c557182adc5cd9","version":"0.1.0"}
```

### `GET /v0/instruments`

Returns what `caliper list` prints for discovered instruments in the same order: search order, then id, then highest version first. The fields carry these values:

- `status` is the word that `caliper list` prints, such as `READY`, `ACTIVE` for the open instrument, `REFUSED`, or `SHADOWED`.
- `kind` is `library` for a compiled library instrument or `blueprint` for an [instrument written as a blueprint](../instruments/manifest.md#blueprint-based-instruments).
- `reason` is the text printed under the instrument by `caliper list`. It is empty for a `READY` instrument.

<!-- output: GET /v0/instruments -->
```json
{"instruments":[{"folder":"/path/to/build/instruments","id":"com.example.my-viewer","kind":"library","reason":"","status":"ACTIVE","version":"0.1.0"}]}
```

### `POST /v0/instruments/{id}/launch`

Opens the page for the instrument with that manifest ID. The route runs the command `app.launch` from the origin of the token, and it has no rule of its own. The journal records the launch without a document undo step. The `app` event reports the page after the frame applies the change. If no workspace is open, the app opens the default workspace first.

The library of an instrument is native code that runs with your rights on this computer. As a result, a launch that starts a library waits for your card in the modes Ask and Accept edits. No rule of a session and no saved rule removes this card. The mode Allow all runs the launch without a card. The mode Read only refuses it with `command.denied`. A launch from the origin `api` or from Caliper AI in its widget role also waits for your card.

The card names the instrument and the library file. Your approval holds for that file as it is at that time. If the file changes before you decide, the launch needs a new card. A launch of the instrument that the page already shows starts no code and needs no card.

`caliper shot` has no window, thus nobody can decide a card there. Name the first instrument with `--launch`. To let a client of `api.json` launch another library there, set the mode Allow all for `mcp` in the [permissions file](side-chat.md#permissions-file).

A launch that waits returns HTTP `409` at once with the approval ID:

<!-- output: POST /v0/instruments/{id}/launch -->
```json
{"approval":"ap-3","code":"command.needs_approval","error":"app.launch needs the person's approval. Read the approval event with events.wait for the decision."}
```

Follow the decision with `events.wait`, and read the response with `approval.result`, as for [each other command](#post-v0commandsname).

The app releases the previous instrument first and keeps the run attached.
If the launch fails, the app stays on the start screen and reports the reason in Activity.

For an [instrument written as a blueprint](../instruments/manifest.md#blueprint-based-instruments), the page is the blueprint page ([Caliper CLI](../reference/cli.md)). The response arrives after blueprint validation, and the page opens a frame or two later via `instrument.open` from the token origin. If the open blueprint has unsaved changes, a launch from `mcp` or `agent` waits on an approval card in the app. That response returns at once with `status` `PENDING_APPROVAL` instead of `ACTIVE` and a `note` that explains the wait. A denial leaves the open blueprint unchanged.

<!-- output: POST /v0/instruments/{id}/launch -->
```json
{"already_open":false,"id":"local.attention-entropy","note":"Accepted, not open yet: opening it would replace the open blueprint's unsaved changes, so it waits for the person's approval in the app. blueprint.get names the open blueprint once it has opened; if the person denies it, the open blueprint stays as it is.","status":"PENDING_APPROVAL","version":"0.1.0"}
```

The app can check for unsaved changes while a command job runs. On macOS, a library launch answers `PENDING` until its host supplies the first complete frame. `GET /v0/instruments` then reports `ACTIVE`. Other completed launches answer `ACTIVE`. A launch with your session token opens a blueprint at once, and ⌘Z restores the unsaved blueprint.

<!-- output: POST /v0/instruments/{id}/launch -->
```json
{"already_open":false,"id":"com.example.my-viewer","status":"ACTIVE","version":"0.1.0"}
```

If a library launch returns HTTP `409` with the error `The previous instrument process is still closing.`, wait for cleanup and retry. The app keeps the current page open for this response.

<!-- by hand: No declaration maps launch results to HTTP status codes. -->
| Status | Condition |
|---|---|
| 200 | The app accepted the launch. `ACTIVE` means the page is open. On macOS, `PENDING` means the library host has not supplied its first complete frame. `already_open` is true when the page was already open. |
| 400 | The id is not 1 to 128 characters of lowercase `a-z`, `0-9`, and `-` in non-empty dot-separated segments. |
| 404 | No folder in the search order holds an instrument with that id (`app.instrument_not_found`). |
| 409 | The launch waits for your card (`command.needs_approval`), or the mode Read only refuses it (`command.denied`). The previous process is still closing. Other launch refusals include the `caliper list` status and reason. Launch failures include the loader reason. The field `code` gives the code of the command. |

### `GET /v0/capture.png`

Both `GET /v0/capture.png` and `capture.frame` return an opaque PNG. Caliper App and a browser with the browser access token receive the whole window. Each other client receives only the content of the page, and this includes a script with the API token. The image excludes the page bar, the status bar, the jobs tray, Activity, chat and approval cards. The rest of the image has the background color.

<!-- by hand: Each page decides which content to draw for a capture. -->
| Page | Content in the Image |
|---|---|
| Landing screen | None |
| Live page | The views of the attached script, their tabs and the details of the selection |
| Blueprint page | The panels and controls. In build mode, the canvas or the graph |
| Instrument page | The windows of the instrument |

The image excludes the loading cover of the page and the focus frame of a panel.

- In the app window, the PNG has the framebuffer resolution. Metal and Linux Vulkan support window capture, including hidden windows ([`--hidden`](../reference/cli.md#hidden-window)). Capture answers 501 with the reason if the renderer lacks window capture support.
- In windowless mode, the PNG has the size set by `caliper shot --size` (1600 by 1000 by default).

The result of `capture.frame` includes `unsettled`. This list gives the IDs of panels that await data or show an earlier result. It includes visible UI panels that await their first picture or show a picture from earlier inputs. The list and the image refer to the same frame. The command does not wait for these panels. The PNG endpoint returns only the image.

The PNG endpoint returns 504 if no frame draws the capture within 5 seconds. Once a frame draws it, the server waits for the pixels.

### Wire Protocol Stream

`GET /v3/stream` is the primary WebSocket endpoint for the [Caliper Net](../reference/wire-protocol.md), and `api.json` advertises it in `stream_url`. `GET /v0/stream` is its `/v0/` alias on Caliper API with identical checks. Both paths run the hub of [`caliper serve`](../python/stream-links.md#hub-setup) on the HTTP interface port with the app in the hub role. Producers connect as sessions, and viewers list and attach to sessions under standard hub rules.

Because the stream uses the protocol path, every wire client attaches unchanged: `NetSource` in the app, `caliper-viewer --url`, the attach pane link field, and `<caliper-view>`. Clients pass the token in the URL query. Your session token, the token in `api.json`, and an agent token open the stream, while the viewer token cannot.

<!-- fragment: Supply the session token from Caliper App. -->
```text
ws://127.0.0.1:7341/v3/stream?token=<token>
```

A stream opened with the token from `api.json` or an agent token only watches. It receives data and control state, its `WELCOME` sets `control` false, and the hub answers any `CONTROL` with `forbidden`. Thus an agent cannot pause, step, change a parameter, or run an action directly on the stream. It cannot publish either: the hub answers a producer `HELLO` with `unsupported` and closes with code 4002.

Only a connection opened with your session token may send controls. As with `caliper serve`, the hub forwards controls only when the app started with `--allow-control` beside `--api`. Without it, the hub answers every control with `forbidden` ([Hub Setup](../python/stream-links.md#hub-setup)). Clients that keep every route under the HTTP interface prefix can use the `GET /v0/stream` alias. The stream carries data, viewer events, and (from version 3.1) controls, never host commands.

### `GET /v0/commands`

The endpoint returns the command descriptors. The registry supplies these descriptors and the [MCP Command Reference](../reference/mcp-commands.md).
The reference gives the nested keys, limits and stated refusal codes for each command.
Each entry gives a summary, examples and JSON Schemas for the arguments and the result. A [command job](run-control-and-events.md#command-jobs) also has a schema for its final output. It also flags whether the command mutates, is destructive, runs on the frame thread, or allows agents (`agents`). Its `effect` controls mode treatment: `read` for reads and proposals, `edit` for open blueprint edits, `run` for commands that act on a run, and `change` for other state changes.

`caliper-mcp` and `caliper-agent` build their tool lists from this table. For the token in `api.json` or an agent token, the table omits commands with `agents` false, which [Session-Only Commands](../reference/mcp-commands.md#session-only-commands) lists. The command layer refuses those tokens with `command.not_allowed`, and an agent reverts changes through ordinary edits instead.

<!-- output: GET /v0/commands -->
```json
{"commands":[{"agents":true,"args":{"additionalProperties":false,"properties":{},"required":[],"type":"object"},"brief":"...","destructive":false,"effect":"read","examples":[{}],"frame_thread":false,"mutates":false,"name":"app.info","result":{"...":"..."},"summary":"..."}],"version":0}
```

### `POST /v0/commands/{name}`

The [OpenAPI 3.1 document for Caliper API](https://sternbild-org.github.io/caliper/docs/reference/caliper-api.openapi.json) lists each command path and its argument and result schemas. The docs site publishes this document. Caliper App does not serve it.

Runs the command `{name}`, such as `blueprint.new` or `panel.patch`. The body holds command arguments as a JSON object of at most 1 MiB, with `Content-Type: application/json` and `Content-Length`. The server accepts these headers.

<!-- by hand: No declaration maps each command header to its accepted values and effects. -->
| Header | Meaning |
|---|---|
| `X-Caliper-Origin` | Ignored. Origin comes from the token ([Command Origin](#command-origin)). With the viewer token it must be `viewer` if present. |
| `X-Caliper-Group` | Optional. Consecutive edits with the same group on one MCP connection undo as one step. |
| `X-Caliper-Turn` | Optional turn ID within one MCP connection. The shared token in `api.json` cannot select a turn. |
| `X-Caliper-Preview` | Optional. Id of a stacked preview from `preview.begin`. Open blueprint edits apply to the preview, and `blueprint.get` reads it. |
| `X-Caliper-Source-Panel` | Browser session only. The percent-encoded ID of the control or panel. |
| `X-Caliper-Parameter-Drag` | Browser session only. The value `1` identifies a drag before release. |
| `X-Caliper-Control-Attachment` | Browser session only. The percent-encoded ID of the attachment that the control showed. |

For an `integer` argument, the command handler receives the same integer for `1` and `1.0`. This rule also applies inside objects and lists.
The JSON parser reads decimals as double-precision numbers. Above 2⁵³, it can round a decimal to a different integer.
For example, `9007199254740993.0` becomes `9007199254740992`. Use `9007199254740993` to keep the exact value.
Caliper refuses a whole decimal outside the range of the signed and unsigned 64-bit integer types.

A browser control sends the same context as a control in Caliper App. A command for an earlier attachment fails with `run.not_attached`. The journal records the release of a control and skips the intermediate values. The server refuses these three headers with status 400 for any other token.

Each command with the shared MCP token makes its own undo step. On a private MCP connection, an explicit group takes precedence over the turn ID.

When `api.json` sets `mcp_connection` to true, an outside client can open `GET /v0/mcp/connection` with its bearer token. The response body holds a private bearer token for subsequent calls. Keep the first socket open until the client disconnects. Socket closure revokes the private token. The [answer of a command](run-control-and-events.md#answer-owner) belongs to this connection. The shared token in `api.json` can submit a command, but it cannot read the answer of a job or an approval response. Each edit approved after closure gets a separate undo step.

An automatic agent turn starts a new step before another edit would exceed the history byte limit. The history discards older steps when it needs space. A preview checks its argument budget before it accepts each edit. One Undo reverses the whole accepted preview. If the workspace changes before the command body arrives, the app refuses the command.

Caliper MCP sends a private token for each connection and a turn hint when the client supplies one. Without a turn signal, consecutive edits can share one step across prompts. An edit of the person, an Undo, a Redo or an explicit group ends the run, and a command of the person that makes no undo step does not end it. The side chat uses its own token and ACP turn boundaries. Each command keeps its approval rule.

The response carries the command layer result envelope with HTTP 200 whether the command succeeded or failed. The server assigns each invocation an id, `api-<n>`.

The session numbers each command that it completes, except a command with the effect `read`. The response header `X-Caliper-Completed` gives this number, also when the command failed. The field `completed` of [`page.snapshot`](#page-snapshot) gives the last number that a page includes. A client thus knows that a page includes its own command when that field is not smaller than the header. A command that did not reach the session has no header.

For a command with a `job_result` schema, the result can contain a job ID. A history command can also complete immediately.
For example, `instrument.list` returns `{"id":"api-9","ok":true,"result":{"job":12}}`.
Read [job events](run-control-and-events.md#command-jobs) for the instruments or the reason for failure.
An approval can also return a job ID in `response.result`.
If another job holds a resource, `command.busy` identifies that job in `error.job`.

Commands act on the builder session workspace (`--workspace` or `CALIPER_WORKSPACE`, else `workspace/` in the app-data folder, as [Caliper CLI](../reference/cli.md#workspace) describes). The first command opens the default workspace, and concurrent commands wait for it. If the workspace fails to open, the command answers `command.not_available` with the reason, and the next command tries the open again. `GET /v0/commands` needs no workspace. When `instrument.open` succeeds from any origin, the app opens that instrument on the blueprint page. With no blueprint open, `blueprint.get` answers `{"open": false}` rather than an error, and with one open it answers `"open": true` with the blueprint.

<!-- output: POST /v0/commands/{name} -->
```json
{"id":"api-7","ok":true,"result":{"applied":true,"diff":"...","id":"note","warnings":[]}}
{"id":"api-8","ok":false,"error":{"code":"blueprint.no_open_blueprint","message":"...","where":""}}
```

The command layer reports command errors inside the same envelope:

- `command.unknown` for an unknown command name. Thus HTTP 404 always means the app lacks a command layer.
- `command.invalid_args` for schema failures, non-object JSON bodies, or nesting deeper than 64 levels. A null or empty string on an optional argument counts as omitted when its schema excludes that value.
- `command.invalid_invocation` for a malformed group or preview id.
- Any error raised by the command itself.

Request-level faults keep their HTTP status codes ([Errors](#errors)).

For [`events.wait`](run-control-and-events.md#events), omit `session` and `cursor` on the first request.
On each subsequent request, send `result.session` and `result.cursor` as `session` and `cursor`.
Every cursor needs the matching session ID, even if the cursor is zero.
If the ID is absent or different, the command returns `events.other_session` with the current ID in `error.session`.
Start a new read without the old pair.

**Approval.** When a command needs review, every origin gets HTTP 200 with `command.needs_approval` and `error.approval` at once.
The command waits for the person to decide.
The request releases its connection.

<!-- output: POST /v0/commands/{name} -->
```json
{"id":"api-9","ok":false,"error":{"approval":"ap-3","code":"command.needs_approval","message":"...","where":""}}
```

Read [approval events](run-control-and-events.md#approval-events) for this ID.
Each request starts with `requested` and ends with `allowed`, `denied` or `cancelled`.
The card has no time limit.
Use `approval.cancel` with `{"approval":"ap-3"}` to withdraw a request.
The connection that sent the command or the person in Caliper App can cancel it.
A withdrawal or session closure ends the request with `cancelled`.
The stand-in server also releases a follow when the client disconnects.
Read `approval.result` for the command response.
Only the [connection that sent the command](run-control-and-events.md#answer-owner) or the person in Caliper App can read the response, because a decision event can reveal the approval ID.

The app displays each pending approval as a card above the jobs tray on every page. The card shows the origin badge (`Caliper MCP`, `Side chat`, `Caliper AI`, `Caliper API`, `UI piece`, `App` for your own panels, or `Caliper Web` for the page of your browser session), the command and its target. For a blueprint edit, it shows changed keys with validator warnings and the full diff on demand. For a destructive command, it shows what the command would lose. Choose Approve or Deny, or for rule-eligible commands from the chat agent or `api.json`, choose Allow once, Allow always for this session, or Always allow `<command>`. For a command with a target, such as `run.set_param`, the last two choices name the target. On the blueprint page, affected panels show REVIEW, and stale cards replace automatically if the blueprint changes. If an approved command does not run, its card keeps the code and the reason until your next press in the window or the next card. Hidden app tests decide through `CALIPER_TEST_APPROVALS` ([Host Variables](../reference/folders-and-environment.md#host-variables)).

**`approval.decide`.** The command approves or denies one pending card by its id, as the card's Approve and Deny buttons do. It answers at once, the decided command runs or is refused at the next frame, and `approval.result` reads its outcome. An id that no card waits under answers `command.unknown_approval`. Only the app's own UI and the browser session token, both origin `ui`, run it. The browser session token decides only the card of a `run.start` that it sent itself, in the same session, and gets `command.not_allowed` for any other card. `run.fork` refuses and shows no card. The command layer refuses `approval.decide` to every other origin with `command.not_allowed`, and the HTTP interface refuses it to the viewer token with 403. A journal entry of the browser session holds `"client": "browser"`.

### `GET /v0/approvals/{id}`

Returns the state of a pending or decided approval `{id}`. `state` takes one of three values:

- `pending` while undecided.
- `decided` after a decision, while the registry retains the response. Only `approval.result` returns command output.
- `unknown` for an unknown or evicted id.

A pending approval also reports the command `name`, `origin`, and `review`. For a blueprint edit under review, `review` holds `{"diff", "warnings"}`: the unified diff of canonical blueprint text and validator warnings. For a `piece.update` that moves a pin, `diff` also holds the unified diffs of the piece files, and `warnings` holds the warnings of the piece checks. For `piece.save`, `warnings` holds these warnings too. For a pending `run.start`, only the browser session that sent the request receives `{"interpreter": {"path", "source"}}`. Other requests for that review receive null.

<!-- output: GET /v0/approvals/{id} -->
```json
{"approval":"ap-2","name":"panel.create","origin":"mcp","review":{"diff":"--- a/run42-dashboard.blueprint.toml\n+++ b/run42-dashboard.blueprint.toml\n...","warnings":[]},"state":"pending"}
{"approval":"ap-3","name":"loader.delete","origin":"api","review":null,"state":"pending"}
{"approval":"ap-3","state":"decided"}
```

An id must have 1 to 128 characters from `A-Z`, `a-z`, `0-9`, `.`, `_`, `:`, and `-`. The HTTP interface refuses anything else with 400. Approval ids are not secret, and only the user decides.

### `POST /v0/session` and `DELETE /v0/session`

`POST /v0/session` exchanges the launch code of an Open in browser link for the [browser session](#browser-session). The code comes in the `Authorization: Bearer` header, and the request has no body. The first exchange answers:

<!-- output: Browser session launch code exchange -->
```json
{"asset_token":"<asset token>","origin":"ui","token":"<browser session token>"}
```

A code that is used, older than 60 seconds or replaced by a newer link answers 401. A second exchange of the code that opened the live session, within the code's 60 seconds, also ends that session, as RFC 6749 (section 4.1.2) asks for a code used twice. After that time, the code is only refused, and the session continues. The viewer token gets `{"origin":"viewer"}` and opens no session, thus the page of the read-only link learns that it reads as before. Any other token answers 403. The page keeps the session token in its memory. It removes the code and the instrument id from its address, because it shows the instrument of the app window. When the page unloads for good, it sends `DELETE /v0/session` with the session token. That request ends the session and answers `{"ended":true}`.

### `GET /v0/blueprint`

Serves the Caliper Web instrument page. The page reads `token` and `instrument` from `/v0/blueprint?token=<token>&instrument=<id>`. A launch code is exchanged at `POST /v0/session` before the page reads data. The page of a browser session does not use the instrument id, because it shows the instrument of the app window. Without an instrument id, a viewer link uses `instrument.list` to show links to saved instruments. The content security policy of the response restricts the page to the server origin and permits WebAssembly execution. It permits one inline script, which it names by its SHA-256 hash. It also sets `Referrer-Policy: no-referrer`.

A request with a missing, wrong, used or expired token gets the same page with the status 401. The page is a file of the build and holds no data of the app. The app refuses its reads too, and the page shows Access refused.

The page uses the app blueprint runtime compiled to WebAssembly. One WebGPU canvas draws the instrument, including its layout and pieces. The page reads its instrument through `page.snapshot` and uses a local mirror of the session. On a viewer link, a pick and a control value stay in the page. In a browser session, the controls of the instrument send their commands to the app session. The page has no control that changes the layout. The [Page Snapshot](#page-snapshot) section describes the response.

The app serves three module files beside the page. Their requests use the viewer token or the browser session asset token in the query. Your session token can also read them.

- `GET /v0/blueprint/caliper-views-loader.js`
- `GET /v0/blueprint/caliper-views.js`
- `GET /v0/blueprint/caliper-views.wasm`

The HTTP interface serves only these three names from one folder. Each file is at most 64 MiB. The folder comes from `CALIPER_WEB_DIR` if set. Otherwise, the app uses `web/` in app Resources or beside the executable. A source tree can use `sdk/python/caliper/_web`, where `tools/package/build_wasm.py` writes the files. Missing files return 404, and the instrument renderer cannot start.

The page shows `WebGPU unavailable` when the browser cannot use WebGPU. A renderer startup failure shows `No blueprint`. A graphics error that stops the page shows `View Stopped` and a `Reload` button. An expired link or session shows `Access refused`. On a viewer link, a missing instrument shows `Missing instrument`. A browser session shows `No instruments` when the project has none, and `No blueprint` when none of them opens.

On a browser session page, `Reload` starts the renderer again with the session that the page holds in memory. On a viewer page, `Reload` opens the viewer link again. The page waits for this button after a graphics error.

In a browser session, the page shows the instrument of the app window and has a tab for each instrument of the project. A tab sends `instrument.open`, thus the app window opens the instrument and the page follows it. When the app window opens another instrument, the page follows too. The page does not read `instrument` of its address. The page covers the display during a tab, run, or workspace change until every panel has a snapshot and the runtime can draw it. The viewer link stays on the named instrument. If the app does not have the named instrument open, the viewer shows a banner and reads its saved data.

During a temporary loss of the connection, the page dims the last view and shows **Disconnected from Caliper server**. The page restores input after it accepts a snapshot and draws the instrument. The page stops its reads if the app refuses the credential.

### Panel Data

`panel.data` remains available to API clients and viewer tokens. It reads one resolved panel or layout control and can read a saved instrument without opening it.

`panel.data` returns programs for a scene panel and control state when given a layout control id. `panel.data` bounds its payload sizes. A line above 8,192 points reduces to a min/max envelope of 2,048 buckets. Grids and images sample to at most 2,048 per side and 100,000 points. Histograms return bin counts, tables return at most 1,000 rows with text cells cut at 256 characters, and text panels return one value.

For an open instrument, `panel.data` withholds all slots and entities while a required source is pending. A pending on-demand source does not prevent the reply from including other data.

Each series line carries `name`, matching the app label. Columns use column names, while window or live sources use source names with `[row]` for matrix rows. Series data includes `x_name`.

A control answers `primitive: "control"` with `data` containing `id`, `kind`, `title`, `bind`, `value`, `text`, `enabled`, and `why`, plus `min` and `max` where defined.

A scene panel also includes `programs`, one entry per piece instance targeting that panel. Each entry holds `id`, `title`, `piece` (`name`, `version`, `from`), `state`, `error`, `instance`, `params`, and `resources`. In state `ready`, `instance` holds the wire `PROGRAM` fields: pin hash, manifest, `bind`, current `params`, panel, segments, `common`, `derive`, and `draw`. `resources` holds the newest kept version of each published resource at the session cursor as `{resource, step, version, count, stride, width, height, format, elements, base64}`. Closed saved instruments receive no resources. Library, workspace, and inline pieces travel identically without exposing file paths. Foreign blueprint programs without a reviewed hash keep state `review` and error `program.needs_review` with no files, while missing or hash-mismatched pieces report `refused` with no files. One response holds at most 64 programs and 32 MiB of resources. The panel `version` tracks programs and resource updates, thus `known` still returns `unchanged` while idle.

Numeric arrays travel as `{"dtype": "f32" | "f64", "shape", "base64"}` using little-endian bytes in base64, while tables, cells, and counts travel as JSON. Passing a previous `version` as `known` returns `unchanged` with no payload until the sources, the blueprint, the catalog, or the state of the run change. The app resolves panel data again when its inputs change.

<!-- output: POST /v0/commands/panel.data -->
```json
{"id":"api-12","ok":true,"result":{"bounds":[],"data":{"bound_sources":[],"lines":[{"binding":"metrics.loss","count":200,"name":"loss","last":0.12,"row":null,"x":{"base64":"...","dtype":"f64","shape":[200]},"y":{"base64":"...","dtype":"f64","shape":[200]}}],"steps":200,"x_index":false,"x_name":"step"},"error":null,"panel":"curves","primitive":"series","state":null,"unchanged":false,"version":"3f2a9c0b5d17e640"}}
```

A panel with unreadable data answers with the resolver `error`, such as `resolve.unavailable` for an unattached live source. A panel with incompatible or empty data answers with a `state` object. Its `kind` is `mismatch` or `empty`, and its `detail` states the reason.

### Page Snapshot

`page.snapshot` supplies the Caliper Web instrument page. The page draws with the app blueprint runtime compiled to WebAssembly. The browser session token and viewer token can call this read command. The command is hidden from agents, and the `agent` and `mcp` origins receive `command.not_allowed`.

The response has two parts. Each part has a version. The blueprint part holds the blueprint and the workspace pieces that its programs pin. The server checks the pinned hash and the review status before it sends a manifest and files. If a check fails, the piece entry gives the error and omits the files.

The frame part holds panel data, state and control values, picks, the cursor, retained steps, and resources at the cursor. It also holds run state, progress, load data, and panel notices. A notice gives the reason of a refused command of the panel, or of a refused program that the panel reads. When the run of the page failed, `load.reason` says how the script ended and gives the location of the output log in the workspace. It never gives a line of the output, because the viewer token cannot call `run.logs`. All panels read the same source publication in a frame. Resource data includes only published resources for eligible UI and scene programs and their bound inputs. Audio sample data stays on the audio route.

For an instrument that a window shows, at the app cursor, the frame comes from the frame snapshot that the app window draws. The snapshot holds a page for each shown instrument, and all its pages belong to the same publication. The snapshot includes the effects of commands and job replies that the session applied before the request in queue order. A job that still runs contributes its result only after the session applies its reply. Such a frame has the optional list `shown`. Each entry gives the phase of a panel as `loading`, `settled` or `held`. A `loading` entry has no data, and its `wait` names the bound sources with their states. A `settled` entry has complete data or an explicit state. A `held` entry has the last shown data and the `wait` for newer data. The field `data` is the index of the entry in `panels`, and `own` carries the data when it is older than the entry in `panels`. The list includes each kind of panel. A private cursor and a saved instrument that no window shows have their own panel phases.

The browser session receives `frame.run_attachment`, which identifies the script that the frame shows. The frame version changes when the attachment changes. The field `frame.run_state.why_not` gives the reason when the person cannot change the run. A viewer token gets neither field because these details belong to the person.

The optional `frame.readout` holds what the run bar of the app window shows. It gives the state of the run and its newest step. While the run makes steps, it also gives the rate in steps per second. For the built-in MNIST demo it also gives the batch accuracy and the loss. Each reading has the step of its measurement. The instrument page draws its run bar from this field. A viewer token gets the state, the step and the rate without the readings. The field is absent when the app window shows no run.

The optional `frame.late` names each panel whose live source is behind the run. Each entry has the step that this source has in the same frame and `age_ms`, which is the time since that data arrived. The server writes the age when it answers, and time alone makes no new frame version. Thus the page adds only the time since the answer. A viewer token does not get this field.

The optional `frame.app_evaluates` is `true` while the app window draws the panels of the instrument. The pieces of the app window then run the evaluations that the states of the instrument ask for, thus a control of the page that writes a state is of use. The field is absent while the app window shows Home, another file or the graph of Build, and for a viewer token.

The optional `frame.workspace_generation` is an opaque identifier for the workspace session. It stays the same across tab changes and changes when the app opens a new workspace session. The `session` field of `events.wait` gives the same identifier. The frame version includes this identifier. A frame from an earlier app can omit the identifier. A source or slot with an evaluation can carry `evaluation_id` and `parent_evaluation`.

The [page snapshot reference](../reference/mcp-commands.md#pagesnapshot) lists the arguments. A request reads the instrument of the app window or a named instrument. The page sends the versions that it has, and the response omits each part whose version did not change. The page can also ask for its own held step or for the latest publication. The frame echoes that step as `page_step`. When retained steps exist, the app clamps a held step to the current retained range. The request leaves the app cursor unchanged.

An answer to the browser session also describes the project of the app window. The field `tabs` lists the saved instruments in the order of the tab row, with the marks that a tab shows. The mark `unread` is `true` while the instrument has live data that the app window did not show yet. The field `workspace` gives the name of the project folder. The field `allow_all` says for whom the permission mode Allow all is on, and it is absent when agents ask before a command. The field `device` names the accelerator of the computer. The field `link` describes the connection of the app with the script, and `agent` describes the agent of the side chat. These two have the text, the tooltip and the tone of the item in the status bar of the app window. The field `tabs_busy` is `true` while the app window takes no press on a tab, because an instrument opens or a dialog waits. The field `save` holds the question about unsaved changes while it waits for the person. One version, `tabs_version`, belongs to all of these fields. A client that sends it as `known_tabs` gets the fields only when they changed. A viewer token gets none of them, because a viewer link shares one instrument and not the project.

The project also holds what the page needs to start a run. The field `run` gives the script and the arguments that **Run** or **Run Again** starts, and it is absent while a run is live. The field `approvals` lists the cards that wait for the person, with the same text as in the app window. It holds only the cards for the requests of this browser session. The field `decided` gives the result of each decided card, or the reason of a refusal. When a decision came too late for a changed file, `decided` names the new card.

While the app window shows the pad of Stroke Evidence, an answer to the browser session for that instrument also has the ink. The part `ink` gives the panel, the 28 by 28 cells, the state of the pad and the pen input that the ink has. The ink changes many times in a second and is small, thus it has its own version `ink_version`. A client sends this version as `known_ink` and gets the part only when it changed. A viewer token does not get the ink.

A page sends the pen input of the person with `stroke.input`. The command names the page in `window` and gives each gesture a number that grows. The session keeps the order of all pen input, and the pad of the app window paints it in its next draw. For each page, `ink.taken` then gives the newest gesture and the number of its points in the ink. The page paints its other points over the ink. Thus the person sees each point at once, and no point shows two times. When the app window closes a gesture, its later points change nothing.

If no frame takes `page.snapshot` within 5 seconds, the server returns 504. With `follow: true` and a nonempty `known_frame`, the request then waits for a different frame version of its instrument at the app cursor. A change of another instrument does not end the wait. The wait has no time limit. A session close returns `command.shutdown`. A disconnect ends the wait. A client that sends the field `completed` of its last answer as `known_completed` also gets an answer after each later command. When the command changed nothing on the page, that answer has the new number and no frame part. In the same way, a client of the browser session that sends `known_tabs` or `known_ink` also gets an answer when the project or the ink changed. A request with `cursor_step` or for a saved instrument that no window shows returns at once.

A client of the browser session can show an instrument that the app window does not show. The page of Caliper Web does not use this. The client gives its page an ID in the argument `window` and names the instrument in `instrument`. Then the session keeps the steps of this instrument and publishes its page with each frame. Playback continues while such a page shows an instrument, also when the app window shows another page of the app. Two pages with one instrument share its values and its cursor.

The page stops to show its instrument in these cases:

- Its waiting request closes without an answer.
- It names another instrument with the same `window`.
- The browser session ends.

A command of such a page names the same instrument in `instrument` ([Instrument of a Command](scene-and-state-tools.md#instrument-of-a-command)). A command without it acts on the open blueprint of Caliper App. `run.eval` with `instrument` reads a source of that instrument. It gives `interpret.refused` when no window shows the instrument, because the result goes to the window.

A viewer link cannot select an instrument for the session, and `window` changes nothing for it. The reason is that a shown instrument uses the memory and the work of the app.

The field `displayed` is true when a window shows the instrument. For a saved instrument that no window shows, `displayed` is false. The response includes the saved blueprint, its pinned workspace pieces, and panel data as `panel.data` reads it. It excludes session values, picks, cursor, kept steps, resources, run data, and notices.

The app frame thread compares versions and resolves panels when their data changes. When nothing changed, the next answer uses the same frame. A separate thread reads the workspace pieces and writes the response as JSON. The thread writes each answer for its own request, in the order in which the app answered the requests. Thus requests of one browser session with different arguments each receive their own answer. The thread writes nothing for a request that ended before its turn.

## Threads and Limits

Commands, launches, instrument lists, audio clips and approval lookups wait until the frame thread takes the request. The server sets no time limit for this wait except for [`page.snapshot`](#page-snapshot) and [PNG capture](#get-v0capturepng). If a client needs a time limit, it must end the call itself. The queue holds eight requests. The ninth request gets 503 with `Retry-After: 1`.

After the frame thread takes a command, the request waits for the result or the [approval ID](#post-v0commandsname).

The API applies these limits to calls and requests.

<!-- BEGIN checked registry settings api -->
| Setting | Value | Application |
|---|---|---|
| Frame timeout ms | 5000 | Wait for a frame to draw the PNG capture or take `page.snapshot`. |
| Launch code life ms | 60000 | Exchange the launch code once within this interval. |
| Max command body | 1048576 | Count the bytes of the JSON request body. |
| Max json depth | 64 | Check the depth of the command JSON. |
| Max pending calls | 8 | Count calls in the queue for the frame thread. |
| Max commands | 32 | Count active and held command requests together. |
| Blueprint asset max bytes | 67108864 | Check each WebAssembly asset separately. |
<!-- END checked registry settings api -->

The HTTP listener shares the WebSocket transport. The transport has these defaults.

<!-- BEGIN generated registry limits ws -->
| Limit | Value |
|---|---|
| Outbound byte budget for one WebSocket connection send queue. | ram_share (share=0.01), floor 512 MiB |
| Maximum wait in milliseconds for a complete HTTP head on the shared HTTP and WebSocket listener. | 60000 |
| Idle interval in milliseconds between HTTP body reads on the shared listener. | 60000 |
| Idle interval in milliseconds for HTTP response writes and blocked WebSocket writes. | 60000 |
| Maximum wait in milliseconds for a peer WebSocket close frame before socket drop. | 10000 |
| Default peer close wait in milliseconds during WebSocket server shutdown. | 10000 |
| Default WebSocket opening timeout in milliseconds for the native and direct WebAssembly clients, including TCP connect and HTTP upgrade. | 10000 |
| Maximum byte size of an HTTP request or response head in WebSocket and loopback HTTP. | 16384 |
| Maximum concurrent TCP connections accepted by the WebSocket server. | 1024 |
| Maximum inbound bytes read per socket poll iteration on one WebSocket connection. | 4194304 |
<!-- END generated registry limits ws -->

The hub has a separate limit for all TCP connections. It counts HTTP requests and streams together.

<!-- BEGIN generated registry limits hub_max_tcp -->
| Limit | Value |
|---|---|
| Maximum total TCP sockets accepted by one hub, with plain HTTP doors counted. | 512 |
<!-- END generated registry limits hub_max_tcp -->

<!-- by hand: The request handlers have no declaration that maps each limit to a reply or a connection action. -->
| Limit | Response Beyond Limit |
|---|---|
| Frame deadline for PNG capture and `page.snapshot` | 504 |
| Concurrent requests queued for frame thread | 503 with `Retry-After: 1` |
| Request header size | 431 |
| Command body size | 413 from header without body read |
| Complete request head | 408 |
| Idle interval between command body reads that transfer bytes | 408 |
| Idle interval between response writes that transfer bytes | Connection closes |
| Held commands (active or queued) | 503 with `Retry-After: 1` |
| Concurrent TCP connections, stream included | Connection closes |

A held command waits until the command layer replies with the result or the reason for refusal.

A request with `follow: true` for `events.wait` or `page.snapshot` can wait for a result until the session closes. Keep both sides of the connection open until the answer arrives. Each connection carries one request, and Caliper ignores extra bytes during the wait.

If the client disconnects or closes only its sending side, the server removes the request from the queue. A command that the frame thread already took runs to completion, but the server drops its answer.

Stream bounds match hub bounds ([Hub Setup](../python/stream-links.md#hub-setup)). When the app exits, each held command that has its answer receives it. That answer is its result or `command.shutdown`. Each other pending request receives 503.

The development stand-in uses `CommandServer`. Its HTTP limits follow [nginx 1.28.0](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_core_module.c).
The complete request head must arrive within 60 seconds. Each body read and response write allows 60 seconds between byte transfers.
Input expiry answers with HTTP 408. Output expiry closes the connection.
Before close, the stand-in reads unread input for at most 30 seconds, with at most 5 seconds between reads that transfer bytes. It stops before the next read once it has drained at least 8 MiB. The last read can cross that threshold by part of a 16 KiB chunk.
The [nginx HTTP core documentation](https://nginx.org/en/docs/http/ngx_http_core_module.html#client_body_timeout) describes these intervals.

## Errors

The HTTP interface answers errors with a JSON object `{"error": "<what went wrong>"}`. A refused launch also gives the `code` of the command, and `approval` while the launch waits for your card. Only a refused token for `GET /v0/blueprint` gets the [page](#get-v0blueprint) instead.

<!-- by hand: No declaration maps request failures to HTTP status codes. -->
| Status | Condition |
|---|---|
| 400 | Malformed instrument id or approval id. For a command: `X-Caliper-Origin` is not `viewer` with the viewer token, a checked header repeats, `Content-Length` is non-numeric, or body is not JSON. |
| 401 | Token is missing, wrong, or revoked. |
| 403 | `Host` or `Origin` header is refused, or the viewer token requests routes beyond the blueprint page, its files and the [permitted reads](#security), or a token of the browser session requests a route outside [its set](#browser-session). |
| 404 | Unknown endpoint or instrument (`app.instrument_not_found`), or a command endpoint in an app without a command layer. |
| 405 | Endpoint expects another method, named in `Allow`. |
| 408 | The complete request head or the command body read exceeded its limit. |
| 409 | The instrument cannot launch, the launch waits for your card, or the workspace changed before command dispatch. |
| 411 | Command request lacked `Content-Length`. |
| 413 | Non-command request carried a body, or command body exceeded the command body limit. |
| 415 | Command body did not use `application/json`. |
| 426 | `GET` on `/v3/stream` or `/v0/stream` was not a WebSocket upgrade. |
| 501 | The renderer lacks window capture support, or the command uses `Transfer-Encoding`. |
| 503 | Frame thread queue full, held command limit reached, or app shutdown in progress. |
| 504 | No frame drew the PNG capture or took `page.snapshot` before the deadline. |

## Worked Examples

These calls use your session token in `CALIPER_API_TOKEN`. The launch of a library waits for your card in the app. With a [token file](#token-file), read the token from that file, for example `export CALIPER_API_TOKEN="$(head -n 1 api-token)"`.

<!-- recipe -->
```sh
export CALIPER_API_TOKEN=<the session token from the start line>
curl -H "Authorization: Bearer $CALIPER_API_TOKEN" http://127.0.0.1:7341/v0/info
curl -H "Authorization: Bearer $CALIPER_API_TOKEN" http://127.0.0.1:7341/v0/instruments
curl -X POST -H "Authorization: Bearer $CALIPER_API_TOKEN" http://127.0.0.1:7341/v0/instruments/com.example.my-viewer/launch
curl -o frame.png -H "Authorization: Bearer $CALIPER_API_TOKEN" http://127.0.0.1:7341/v0/capture.png
```

Command layer calls with your session token:

<!-- recipe -->
```sh
curl -H "Authorization: Bearer $CALIPER_API_TOKEN" http://127.0.0.1:7341/v0/commands
curl -X POST -H "Authorization: Bearer $CALIPER_API_TOKEN" -H "Content-Type: application/json" \
     -d '{"title": "Dashboard"}' http://127.0.0.1:7341/v0/commands/blueprint.new
curl -X POST -H "Authorization: Bearer $CALIPER_API_TOKEN" -H "Content-Type: application/json" \
     -d '{"overwrite": true}' http://127.0.0.1:7341/v0/commands/instrument.save
curl -H "Authorization: Bearer $CALIPER_API_TOKEN" http://127.0.0.1:7341/v0/approvals/ap-1
```

If the instrument already exists, the third call answers `command.needs_approval` with its approval id (`ap-1` here). The last call reads the review. Follow approval events for the decision.

An outside agent uses the token in `api.json`. The edit runs as `mcp`. If the edit needs review, the call returns an approval ID at once. Use a [private connection](#post-v0commandsname) to read the result after review.

<!-- recipe -->
```sh
AGENT_TOKEN=$(python3 -c 'import json, pathlib; print(json.loads((pathlib.Path.home() / "Library/Application Support/Caliper/api.json").read_text())["token"])')
curl -X POST -H "Authorization: Bearer $AGENT_TOKEN" -H "Content-Type: application/json" \
     -d '{"id": "note", "primitive": "text", "options": {"text": "Loss per step"}}' \
     http://127.0.0.1:7341/v0/commands/panel.create
```

In Python:

```python
--8<-- "examples/python/list_instruments.py:script"
```

# Caliper MCP

Caliper MCP (`caliper-mcp`) is the Model Context Protocol server that lets an outside agent drive Caliper App. The agent can be Claude Code, Codex, or a program of your own. The agent starts `caliper-mcp` as a stdio server. The server exposes tools for commands available to agents, a local `tool_schema` tool and read-only resources. App commands use [Caliper API](http-api.md) on loopback. The server answers `tool_schema` locally. The [Side Chat](side-chat.md) hands the same executable to its chat agent.

## Requirements

1. Caliper App with Caliper API enabled: `caliper --api`, or the app with a chat agent started in the side chat, which starts the HTTP interface itself ([App Startup](http-api.md#app-startup)).
2. `caliper-mcp`, which ships beside the `caliper` executable.

When the HTTP interface starts, the app tries to write the **connection file** (`api.json`) in the app-data folder ([Folders and Environment](../reference/folders-and-environment.md#app-data-folder)) with mode 0600. An example path is `~/Library/Application Support/Caliper/api.json` on macOS. The app removes the file when it exits. If the write fails, the app prints a warning and continues, and `caliper-mcp` cannot find the HTTP interface. Thus the refusal `mcp.no_api_file` names two causes: Caliper API does not run, or it runs and could not write the file ([Connection File Failure](http-api.md#connection-file-failure)).

The file holds the address and token for outside agents. That token runs commands as origin `mcp`. In Ask mode, edits to the open blueprint wait for approval unless a session rule or a saved rule permits them. Accept edits and Allow all permit ordinary edits without a card. A command that runs a script or starts the library of an instrument waits for a card that no rule removes, and only Allow all runs it without one. Deletion depends on the permission mode. In Allow all, some commands still require approval ([Command Origin](http-api.md#command-origin)). Your session token permits blueprint edits without review. Destructive commands can still require approval. The app prints it on the start line or reads it from your token file (`--api-token-file`). The app writes it to no file, and `caliper-mcp` never needs it.

For app calls, `caliper-mcp` reads the connection file. The client configuration needs no token or key. It also follows an app that restarts on another port. It locates the file as the app does: `--api-file` if given, otherwise `$CALIPER_DATA_DIR/api.json`, otherwise `api.json` in the OS app-data folder. Thus an agent configured once works with every run of the app that uses the same app-data folder.

## Command Line

<!-- fragment: Choose one invocation and supply the paths for the selected options. -->
```text
caliper-mcp [--api-file <path>] [--docs <dir>] [--sdk <dir>] [--origin mcp|agent]
caliper-mcp --version | --help
```

The `--version` option and the initialization response use the same server version. The `CALIPER_MCP_VERSION` declaration in `src/agent/mcp/server.cpp` supplies this value.

<!-- by hand: The options are literals in usage_text() in src/agent/mcp/main.cpp. -->
| Option | Argument | Meaning |
|---|---|---|
| `--api-file` | &lt;path&gt; | Connection file to read in place of `api.json` in the app-data folder |
| `--docs` | &lt;dir&gt; | Folder of Markdown pages with examples for `caliper://docs/...` resources |
| `--sdk` | &lt;dir&gt; | Folder of Caliper SDK headers served as `caliper://sdk/...` resources |
| `--origin` | mcp or agent | The client uses the origin for connection and turn requests. The default is `mcp`. The side chat passes `agent`. The app derives the origin from the token. |

Standard output carries Model Context Protocol messages only. Diagnostics go to standard error, and each line starts with `caliper-mcp:`. A usage error, or a missing `--docs` or `--sdk` folder, exits with 2. For a usage error, the second line directs you to `caliper-mcp --help`.

## Documentation Pages

The server reads each file in the `--docs` folder as it is. The `caliper-mcp-docs` target copies the pages from `docs/` and replaces each Snippets instruction with its example. Each page keeps its relative path and its `caliper://docs/...` address.

With the Builder on, the default build and the `caliper-mcp` target write the pages to `generated/docs` under the build folder. For the release preset, pass `cmake-build-release/generated/docs` to `--docs`. The Mac app includes these pages in `Caliper.app/Contents/Resources/docs` even when the Builder is off.

## Agent Configuration

Configure the stdio client to start `caliper-mcp`. Command-line arguments are optional. For a custom app-data folder, set `CALIPER_DATA_DIR` or specify the connection file with `--api-file`.

**Claude Code** keeps project servers in `.mcp.json` at the project root:

```json
--8<-- "examples/documentation/mcp.json"
```

The client also accepts the same executable and arguments through its `mcp add` command.

**Codex** keeps servers in `~/.codex/config.toml`, or in `.codex/config.toml` of a trusted project:

```toml
--8<-- "examples/documentation/config.toml"
```

The launch tool reports a pending review through [launch status](http-api.md#post-v0instrumentsidlaunch).
When a command sent through the command endpoint needs review, the tool returns `command.needs_approval` and `error.approval` at once.
Read [approval events](run-control-and-events.md#approval-events) with `events_wait` and the output with `approval_result`.
The card has no time limit. A new connection can see the pending request, but only the [original connection](run-control-and-events.md#answer-owner) can read the answer.

**Custom clients** start `caliper-mcp` as a child process and write one JSON-RPC message per line to standard input. The messages are `initialize` (revision 2025-11-25 or 2025-06-18), `notifications/initialized`, then `tools/list` and `tools/call`. The server also serves revision 2026-07-28, which omits the handshake. See `examples/mnist/` for the MNIST example and agent workflow.

## Tools

Each command in the [command table](http-api.md#get-v0commands) that allows agents becomes one tool. The tool name replaces the first dot with `_` (`panel_create` for `panel.create`), while its title keeps the command name. Each declaration carries the one-sentence brief, the top-level argument names and types, the required list, and the output schema.

The facts of a command have one source, the command table, and these places show them:

- [MCP Command Reference](../reference/mcp-commands.md) is the generated page. Each command has a section with its effect, arguments, result and stated refusal codes.
- The local read-only tool `tool_schema` returns the full argument schema of one tool, with limits, defaults and nested keys. It reads the cached command table, and it contacts the app only when no table is cached. The server marks it with `alwaysLoad` metadata for clients that defer tool schemas. It takes a tool `name`, an optional `path` such as `patch.bind`, and an optional `depth` (`1` by default, up to `32`).
- The output schema of a tool in `tools/list` describes its result. [`GET /v0/commands`](http-api.md#get-v0commands) gives the schemas for each command that the token can use. For a [command job](run-control-and-events.md#command-jobs), the tool returns a job ID. Read the final output with `events_wait`.
- [Refusal Codes](../reference/refusal-codes.md) is the generated list of the codes that a command can return.

The other pages of this section say what the tools are for and how they work together:

- [Saved Instrument Commands](../instruments/manifest.md#saved-instrument-commands) covers the tools that save, copy, rename and remove instruments.
- [Run Control and Events](run-control-and-events.md) covers the tools that act on the attached script, the interventions and `events_wait`.
- [Managed Runs](managed-runs.md) covers the tools that start, stop and read scripts of the workspace.
- [Scene and State Tools](scene-and-state-tools.md) covers entities, cameras, state, picks, the time cursor, annotations and the layout lock. [Control Commands](../builder/blueprint-format.md#control-commands) covers the tools that edit controls.
- [GPU Programs](gpu-programs.md) and [Pieces](pieces.md) cover the program tools and the piece tools.
- [Interpretation Tools](interpretation.md) covers feature, trace and patch tools.
- [Launch of an Instrument](http-api.md#post-v0instrumentsidlaunch) covers `app_launch`, which waits for your card when it starts the library of an instrument.

`blueprint_new` and `blueprint_set_text` can hold a draft offscreen as a staged blueprint. While a staged edit of the open instrument waits, the window shows the instrument as before, with the data of its own sources. The values of its states and controls are the same for the window and the edit. `blueprint_check` then renders every panel offscreen at its exact layout rectangle and inspects runtime and layout telemetry. It reveals the staged blueprint when the check passes ([Offscreen Self-Check](instrument-design.md#offscreen-self-check)). The app sets the wait time for [events](run-control-and-events.md#events). A call that follows events has no deadline.

For question-only briefs, `staged: true` drafts, and UI lint rules, read `caliper://docs/agents/instrument-design.md` first ([Instrument Design](instrument-design.md)). Name the published method (authors, venue, year) in `[instrument].description` and copy its exact formula, baseline, and parameter schedule verbatim. Never invent unreferenced `"exploratory"` ranges, window sizes, or custom formulas. Never bake model snapshots or tensor arrays into `ui.luau` (`piece.ui_lint_baked_data`), and bridge `live:probe.*` device tensors through `program_create`. Run batched `run.eval` sweeps dynamically at runtime, and retain the last valid `live:eval.*` output across frames during drags. Keep concurrent calls at `4` or fewer because Caliper API queues at most `8` requests (`max_pending = 8`, `mcp.app_busy`).

`history.undo`, `history.redo`, and the other [Session-Only Commands](../reference/mcp-commands.md#session-only-commands) are absent from the tool list. An agent reverts a change with an ordinary edit. The list comes from the active app table, or from the table built into `caliper-mcp` when no app answers, thus `tools/list` always responds.

Caliper groups consecutive edits from one connection into an undo step. Codex CLI supplies the turn ID in `_meta["x-codex-turn-metadata"].turn_id`. A different ID starts a new step. Each connection has a private credential, so two clients can use the same turn ID independently.

Without a turn ID, two uninterrupted turns can share one step. An edit that you make, an Undo or a Redo ends the group, and a command that makes no undo step does not end it. An explicit group from the agent or the end of the connection also ends it. Each explicit group belongs to its connection. There is no time limit. Each edit that needs approval gets its own card.

An edit you approve after the connection closes gets a separate undo step. An automatic turn can take more than one step when another edit would exceed the history byte limit. Consecutive edits to one blueprint share the first and last snapshots. The history discards older steps when it needs space.

`caliper-mcp` validates call arguments against the full command schema before sending anything. It treats a null or empty string on an optional argument as omitted when the schema excludes it, matching the command layer. A `command.invalid_args` error lists allowed property names or the property description sentence and gives the exact `tool_schema` call. Successful calls return the command result as structured content and text, while PNG results (`capture_frame`, `panel_render`, and each panel and replay frame of `blueprint_check`) return as image content blocks.

A tool error sets `isError` to true. The text block gives the code, message and location. An approval request includes the approval ID. If a job holds a resource, `command.busy` includes its [job ID](run-control-and-events.md#command-jobs) in `error.job`. Follow the job with `events_wait` and submit the command again after the job ends.

- A denial returns `command.denied`. Command cancellation returns `command.cancelled`. Session closure returns `command.shutdown`.
- `caliper-mcp` codes, such as `mcp.no_api_file` when no file exists at the path of `api.json`, `mcp.app_unreachable` when nothing answers on the port in `api.json`, and `mcp.unknown_tool` or `mcp.bad_schema_path` when `tool_schema` receives an unknown tool name or schema path.

Approval behavior depends on the mode set for Caliper MCP clients in app settings (⌘,, under Permissions):

- Ask (default) holds blueprint edits, run commands, runs of a Python loader, and commands that delete or overwrite saved data for your approval card.
- Accept edits applies open blueprint edits at once while keeping them journaled and undoable. Run commands still ask for a card.
- Read only permits reads, dry runs of blueprint edits, preview edits and withdrawal of your own approval request. Other changes return `command.denied`.
- Allow all runs commands without a card, run commands, Python runs and the libraries of instruments included. A copy, a rename, a removal or an overwrite of a saved instrument and the replacement of a blueprint with unsaved changes still wait for your card. The status bar shows `allow all for MCP clients` while this mode stays active.

No mode enables the tool `run_fork`, because Caliper [cannot fork a run](managed-runs.md#fork). The permission to start a run with `run_start` does not include a fork.

The app saves the mode across restarts until you choose another. An approval card can also allow its command for this session or always until revoked in settings. The mode belongs to the app, and the command layer applies it to the token in `api.json`. No client request can choose or change it. Tool annotations always reflect the descriptor table: `readOnlyHint` is true only for a command with the effect `read`, and `destructiveHint` follows the `destructive` flag.

### Request Waits

Commands and the instrument list wait until the app takes the request. Caliper API sets no time limit for this wait except for `page.snapshot` and PNG capture. The ninth request in the [frame queue](http-api.md#threads-and-limits) gets 503 with `Retry-After: 1`. If the client needs a time limit, it must cancel the call itself.

Cancellation or the end of the MCP connection ends the HTTP request. The app removes a queued request. A command that the frame thread already took still runs.

The time limit for a new connection still applies. The 30-second silence limit still applies to writes, to reads after the first byte and to other requests. A 504 from `GET /v0/capture.png` gives `capture.timeout`.

## Resources

Replace `<path>` with a relative path. Use each complete URI as shown.

<!-- BEGIN checked native_tables resource uris -->
| URI | Content |
|---|---|
| `caliper://docs/<path>` | Markdown page under the `--docs` folder |
| `caliper://sdk/<path>` | Header under the `--sdk` folder |
| `caliper://schema/caliper-blueprint-v4.schema.json` | JSON Schema for canonical blueprint JSON |
| `caliper://commands/command_table.json` | Command table that defines the tools |
| `caliper://library/<path>` | Built-in piece library file: a shader module under `lib/` or a piece file under `pieces/<name>/<version>/` |
<!-- END checked native_tables resource uris -->

See [Blueprint Schema](#blueprint-schema) for the file name and format version. All resource folders stay confined. Every path must consist of plain segments whose resolved real path stays inside the root folder.

### Blueprint Schema

This file defines the JSON Schema for the current blueprint format.

<!-- BEGIN generated registry schema -->
| Schema File | Format Version |
|---|---|
| `caliper-blueprint-v4.schema.json` | 4 |
<!-- END generated registry schema -->

# Caliper MCP

Caliper MCP (`caliper-mcp`) is the Model Context Protocol server that lets an outside agent drive Caliper App. The agent can be Claude Code, Codex, or a program of your own. The agent starts `caliper-mcp` as a stdio server. The server exposes one tool per command of the command layer plus read-only resources. It executes each tool call through [Caliper API](http-api.md) on the loopback address. The [Side Chat](side-chat.md) hands the same executable to its chat agent.

## Requirements

1. Caliper App with Caliper API enabled: `caliper --api`, or the app with a chat agent started in the side chat, which starts the HTTP interface itself ([App Startup](http-api.md#app-startup)).
2. `caliper-mcp`, which ships beside the `caliper` executable.

While the HTTP interface runs, the app writes the **connection file** (`api.json`) in the app-data folder ([Folders and Environment](../reference/folders-and-environment.md#app-data-folder)) with mode 0600. An example path is `~/Library/Application Support/Caliper/api.json` on macOS. The app removes the file when it exits.

The file holds the address and token for outside agents. That token runs commands as origin `mcp`. Each edit an outside agent makes to the open blueprint waits on an approval card in the app until you approve or deny it. The same rule holds for each command that deletes or overwrites saved data ([Command Origin](http-api.md#command-origin)). Your session token runs commands without review. The app prints it on the start line or reads it from your token file (`--api-token-file`). The app writes it to no file, and `caliper-mcp` never needs it.

`caliper-mcp` reads `api.json` on every call, thus its configuration needs no token or key. It also follows an app that restarts on another port. It locates the file as the app does: `--api-file` if given, otherwise `$CALIPER_DATA_DIR/api.json`, otherwise `api.json` in the OS app-data folder. Thus an agent configured once works with every run of the app that uses the same app-data folder.

## Command Line

```text
caliper-mcp [--api-file <path>] [--docs <dir>] [--sdk <dir>] [--origin mcp|agent]
            [--command-timeout <seconds>]
caliper-mcp --version | --help
```

| Option | Meaning |
|---|---|
| `--api-file <path>` | Connection file to read in place of `api.json` in the app-data folder |
| `--docs <dir>` | Folder of documentation pages served as `caliper://docs/...` resources, such as the repository `docs` folder |
| `--sdk <dir>` | Folder of Caliper SDK headers served as `caliper://sdk/...` resources |
| `--origin mcp` or `agent` | Origin stated by calls. The app derives origin from the token, thus this flag only repeats it. The side chat passes `agent` |
| `--command-timeout <seconds>` | Maximum call duration, from 1 to 3600 seconds. The default is 130 because a call may wait up to 120 seconds for approval |

Standard output carries Model Context Protocol messages only. Diagnostics go to standard error, and each line starts with `caliper-mcp:`. A usage error, or a missing `--docs` or `--sdk` folder, exits with 2.

## Agent Configuration

Every Model Context Protocol client needs the same inputs for a stdio server: the absolute path of `caliper-mcp` and its arguments. When the app uses a custom app-data folder, the client also needs `CALIPER_DATA_DIR` in its environment.

**Claude Code** keeps project servers in `.mcp.json` at the project root:

```json
{
  "mcpServers": {
    "caliper": {
      "command": "/absolute/path/to/caliper-mcp",
      "args": ["--docs", "/absolute/path/to/caliper/docs"],
      "env": {}
    }
  }
}
```

Add the same entry from a terminal with `claude mcp add --transport stdio --scope project caliper -- /absolute/path/to/caliper-mcp --docs /absolute/path/to/caliper/docs`. The tool timeout of Claude Code exceeds 130 seconds, thus calls that wait for approval need no extra setting.

**Codex** keeps servers in `~/.codex/config.toml`, or in `.codex/config.toml` of a trusted project:

```toml
[mcp_servers.caliper]
command = "/absolute/path/to/caliper-mcp"
args = ["--docs", "/absolute/path/to/caliper/docs"]
tool_timeout_sec = 140

[mcp_servers.caliper.env]
# CALIPER_DATA_DIR = "/path/to/the/app-data/folder"
```

`tool_timeout_sec` matters. Codex stops a tool call after 60 seconds by default, shorter than the 120-second approval window.

**Custom clients** start `caliper-mcp` as a child process and write one JSON-RPC message per line to standard input. The messages are `initialize` (revision 2025-11-25 or 2025-06-18), `notifications/initialized`, then `tools/list` and `tools/call`. The server also serves revision 2026-07-28, which omits the handshake. See `examples/mnist/` for the MNIST example and agent workflow.

## Tools

Each command in the [command table](http-api.md#get-v0commands) that allows agents becomes one tool. The tool name replaces the first dot with `_` (`panel_create` for `panel.create`), while its title keeps the command name. Each declaration carries the one-sentence brief, the top-level argument names and types, the required list, and the output schema.

The facts of a command have one source, the command table, and these places show them:

- [MCP Command Reference](../reference/mcp-commands.md) is the generated page. It lists every command with its effect, its arguments and its summary.
- The local read-only tool `tool_schema` returns the full argument schema of one tool, with limits, defaults and nested keys. It reads the cached command table and does not contact the app. The server marks it with `alwaysLoad` metadata for clients that defer tool schemas. It takes a tool `name`, an optional `path` such as `patch.bind`, and an optional `depth` (`1` by default, up to `32`).
- The output schema of a tool in `tools/list` describes its result. [`GET /v0/commands`](http-api.md#get-v0commands) gives the argument schema and the result schema of every command.
- [Refusal Codes](../reference/refusal-codes.md) is the generated list of the codes that a command can return.

The other pages of this section say what the tools are for and how they work together:

- [Saved Instrument Commands](../instruments/manifest.md#saved-instrument-commands) covers the tools that save, copy, rename and remove instruments.
- [Run Control and Events](run-control-and-events.md) covers the tools that act on the attached script, the interventions and `events_wait`.
- [Managed Runs](managed-runs.md) covers the tools that start, stop and read scripts of the workspace.
- [Scene and State Tools](scene-and-state-tools.md) covers entities, cameras, state, picks, the time cursor, annotations and the layout lock. [Control Commands](../builder/blueprint-format.md#control-commands) covers the tools that edit controls.
- [GPU Programs](gpu-programs.md) and [Pieces](pieces.md) cover the program tools and the piece tools.
- [Interpretation Tools](interpretation.md) covers feature, trace and patch tools.

`blueprint_new` and `blueprint_set_text` can hold a draft offscreen as a staged blueprint. `blueprint_check` then renders every panel offscreen at its exact layout rectangle and inspects runtime and layout telemetry. It reveals the staged blueprint when the check passes ([Offscreen Self-Check](instrument-design.md#offscreen-self-check)). While `events_wait` holds a call, `caliper-mcp` adds its HTTP call margin to the wait.

For question-only briefs, `staged: true` drafts, and UI lint rules, read `caliper://docs/agents/instrument-design.md` first ([Instrument Design](instrument-design.md)). Name the published method (authors, venue, year) in `[instrument].description` and copy its exact formula, baseline, and parameter schedule verbatim. Never invent unreferenced `"exploratory"` ranges, window sizes, or custom formulas. Never bake model snapshots or tensor arrays into `ui.luau` (`piece.ui_lint_baked_data`), and bridge `live:probe.*` device tensors through `program_create`. Run batched `run.eval` sweeps dynamically at runtime, and retain the last valid `live:eval.*` output across frames during drags. Keep concurrent calls at `4` or fewer because Caliper API queues at most `8` requests (`max_pending = 8`, `mcp.app_busy`).

`history.undo`, `history.redo`, and the other [Session-Only Commands](../reference/mcp-commands.md#session-only-commands) are absent from the tool list. An agent reverts a change with a reviewed edit. The list comes from the active app table, or from the table built into `caliper-mcp` when no app answers, thus `tools/list` always responds.

Caliper groups consecutive edits from one connection into an undo step. Codex CLI supplies the turn ID in `_meta["x-codex-turn-metadata"].turn_id`. A different ID starts a new step. Each connection has a private credential, so two clients can use the same turn ID independently.

Without a turn ID, two uninterrupted turns can share one step. A command from you, including Undo or Redo, ends the group. An explicit group from the agent or the end of the connection also ends it. Each explicit group belongs to its connection. There is no time limit. Each edit that needs approval gets its own card.

An edit you approve after the connection closes gets a separate undo step. An automatic turn can take more than one step when another edit would exceed the history byte limit. Consecutive edits to one blueprint share the first and last snapshots. The history discards older steps when it needs space.

`caliper-mcp` validates call arguments against the full command schema before sending anything. It treats a null or empty string on an optional argument as omitted when the schema excludes it, matching the command layer. A `command.invalid_args` error lists allowed property names or the property description sentence and gives the exact `tool_schema` call. Successful calls return the command result as structured content and text, while PNG results (`capture_frame`, `panel_render`, and each panel of `blueprint_check`) return as image content blocks.

Every failure returns as a tool error (`isError: true`) with one text block holding `{"error": {"code", "message", "where"}}`. Codes fall into two groups:

- Command layer codes, such as `command.denied` when you deny a card and `command.approval_timeout` when a card expires after 120 seconds.
- `caliper-mcp` codes, such as `mcp.no_api_file` when the app does not serve Caliper API, `mcp.app_unreachable` when nothing answers on the port in `api.json`, and `mcp.unknown_tool` or `mcp.bad_schema_path` when `tool_schema` receives an unknown tool name or schema path.

Approval behavior depends on the mode set for Caliper MCP clients in app settings (⌘,, under Permissions):

- Ask (default) holds blueprint edits, run commands, and destructive commands for your approval card.
- Accept edits applies open blueprint edits at once while keeping them journaled and undoable. Run commands still ask for a card.
- Read only allows reads, dry runs, and preview edits, and refuses every other change with `command.denied`.
- Allow all runs every command without a card, run commands and Python runs included. An overwrite of a saved instrument and the replacement of a blueprint with unsaved changes still wait for your card. The status bar shows `allow all for MCP clients` while this mode stays active.

The app saves the mode across restarts until you choose another. An approval card can also allow its command for the rest of the run or always until revoked in settings. The mode belongs to the app, and the command layer applies it to the token in `api.json`. No client request can choose or change it. Tool annotations always reflect the descriptor table flags.

## Resources

| URI | Content |
|---|---|
| `caliper://docs/<path>` | Markdown page under the `--docs` folder |
| `caliper://sdk/<path>` | Header under the `--sdk` folder |
| `caliper://schema/caliper-blueprint-v4.schema.json` | JSON Schema for canonical blueprint JSON, format version 4 |
| `caliper://commands/command_table.json` | Command table that defines the tools |
| `caliper://library/<path>` | Built-in piece library file: a shader module under `lib/` or a piece file under `pieces/<name>/<version>/` |

All resource folders stay confined. Every path must consist of plain segments whose resolved real path stays inside the root folder.

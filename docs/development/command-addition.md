# Command Addition

Caliper routes all UI actions, Caliper MCP tools, Caliper API calls, and agent edits through one canonical command table. One table addition updates schema validation, journal records, permission checks, and generated references together.

## Minimal Command Workflow

A minimal read or session command edits four source files and regenerates the generated files. The command table in `registry/commands.toml` defines every command: one `[[commands]]` row per command, and the shared schema pieces in `[fragments]`. The comment at the top of that file explains each key of a row.

Follow these steps to add a minimal read or session command:

1. Append the row at the end of `registry/commands.toml`, and add its shared schema pieces to `[fragments]`.
2. Run `python3 tools/registry.py --write` to write the compiled rows `src/core/commands/command_rows.gen.h` and the JSON table `src/core/commands/command_table.json`. This step needs no build.
3. Run `python3 tools/generate_mcp_reference.py --write` to update [Caliper MCP Commands](../reference/mcp-commands.md).
4. Implement the handler in a domain file under `src/core/session/` such as `session_catalog.cpp` or `session_blueprint.cpp`.
5. Bind the command inside `Session::Impl::bind_all()` in `src/core/session/session.cpp`.
6. Update `kV0[]` and flag checks in `src/core/commands/tests/test_command_table.cpp` and `src/core/commands/tests/test_permissions.cpp`.

## Transport and Agent Exposure

After table registration and session binding, every surface exposes the command automatically with zero transport edits. Caliper MCP (`caliper-mcp`, `src/agent/mcp/`) exposes descriptors as Model Context Protocol tools, and `ApiServer` (`src/app/api/api_server.cpp`) serves them over Caliper API. Caliper AI (`caliper-agent`, `sdk/python/caliper/agent/tools.py`) derives tool definitions from `src/core/commands/command_table.json`, and ACP side chat (`src/app/builder/side_chat.cpp`) calls the same session queue.

## Specialized Command Categories

Specialized commands require hooks beyond the minimal workflow. This applies to blueprint edits, widget previews, host window calls, worker I/O, and deferred interpretability RPC.

| Command Category | Primary Files | Behavioral Rule |
|---|---|---|
| Blueprint edits | `src/core/session/blueprint_edit.cpp`, `src/core/session/session.cpp` | Set `CommandEffect::edit` and bind via `Impl::blueprint_edit` for dry runs, previews, and undo steps |
| Widget-scoped commands | `src/core/commands/inline_chat_scopes.json`, `src/core/session/session_preview.cpp`, `src/core/session/session_permissions.cpp` | List under `targets`, require boolean `dry_run` for edits, and check scope in `Session::Impl::check_scope()` |
| Host-bound commands | `src/core/session/session.h`, `src/core/session/session.cpp`, `src/app/builder/app_session.cpp`, `src/app/builder/approval_cards.cpp` | Add a `SessionHost` method, bind in `Session::set_host()`, and format card text in `approval_what()` |
| Worker commands | `src/core/session/command_jobs.h` | Prepare a job for slow I/O because the frame thread must remain available to draw. |
| Frame barriers | `registry/commands.toml` | Mark a command that needs [frame readback](data-flow-and-threads.md) with `barrier = true`. |
| Deferred interpretation RPC | `src/core/session/intervene_commands.cpp`, `src/core/session/run_control.h` | Submit via `interpretation_command()` and `RunControl::interpret()`, then poll with `request_id` only |
| Resource claims | `registry/commands.toml`, `src/core/session/claims.h` | Declare each resource that the command needs in the `claims` key of its row. A job waits behind the holder of the store writer or the workspace files, and an immediate command gets `command.busy`. No command waits for the history. The `job` field of the row says whether the command returns a job receipt. The registry gives `command.handler_failed` to a handler that starts a job for a row with `JobUse::never`, because the callers of that row read the result from the response. |

Blueprint-edit commands apply pure transforms to a copy of `blueprint::Blueprint`, validate the copy, and return a unified diff. Widget-scoped edits must stay outside `never` and `never_groups` in `src/core/commands/inline_chat_scopes.json`. `Session::Impl::check_scope()` in `src/core/session/session_preview.cpp` confines preview edits to the target panel or source. Commands that overwrite saved files or execute Python code register content-bound or Python approval checks in `src/core/session/session_permissions.cpp`.

Deferred interpretation commands cover `feature.dictionary`, `feature.show`, `feature.examples`, `trace.run`, `trace.status`, `trace.read`, `patch.sweep`, and `trace.validate`. They route through `interpretation_command()` in `src/core/session/intervene_commands.cpp`. The handler checks prompt length (4,096 UTF-8 bytes) and payload size (256 KiB), then calls `RunControl::interpret()`. A follow-up poll sends only `request_id` and sets `output.no_effect = true`, and the registry skips journal records and undo steps.

## Command Rules and Tool Order

Command names must match `group.verb` within 64 characters (`check_command_name()` in `src/core/commands/command.cpp`). The group matches `[a-z][a-z0-9]*`, and the verb matches `[a-z][a-z0-9_]*`. Four words are forbidden inside any command name: `mode`, `rule`, `permission`, and `allow`. The test `src/core/session/tests/test_agent_modes.cpp` enforces this ban, and no agent can alter permission modes or saved rules.

Schema property names in `args` and `result` must never contain secret words: `token`, `secret`, `password`, `api_key`, `apikey`, `authorization`, or `key`. `src/core/commands/tests/test_command_table.cpp` fails on any match outside the allowlist (`key`, `keys`, `positive_token`, `negative_token`). The validator in `src/core/commands/schema.cpp` checks the JSON Schema subset.
It accepts `type`, `properties`, `required`, `additionalProperties`, `oneOf`, `items`, `minItems`, `maxItems`, `enum`, `minimum`, `maximum`, `minLength`, `maxLength`, `pattern`, `description`, `title` and `default`.
Use `oneOf` when exactly one form can apply.
For example, a history command returns a complete move or a job ID.
All object schemas set `additionalProperties: false` unless their result path appears in `command_table_open_paths()`.

In `sdk/python/caliper/agent/tools.py`, `choose_strict()` selects at most 20 strict tools (`MAX_STRICT_TOOLS = 20`, `MAX_STRICT_OPTIONAL = 24`, `MAX_STRICT_UNION = 16`). Selection places write commands (`mutates = true`) first and breaks ties by index in `src/core/commands/command_table.json`. Always append new rows at the end of `registry/commands.toml` to keep prior strict-tool assignments and prompt cache prefixes stable.

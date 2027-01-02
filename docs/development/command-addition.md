# Command Addition

Caliper routes all UI actions, Caliper MCP tools, Caliper API calls, and agent edits through one canonical command table. One table addition updates schema validation, journal records, permission checks, and generated references together.

## Minimal Command Workflow

The command table in `registry/commands.toml` has one `[[commands]]` row per registered command. The table stores shared schema fragments in `[fragments]`. The comment at the top of the file explains each key of a row.

Use `${limits.<entry>}` for a fixed blueprint limit in a command schema or its description. The registry check compares the corresponding bounds in `src/core/blueprint/schema/caliper-blueprint-v4.schema.json` with `registry/limits.toml`. This check also covers records that differ in form, such as a layout edit and a saved layout.

Use `$use` for each repeated field, such as `id`, `binding`, `axis`, `range` or `program_identifier`. The registry check compares these fragments with the saved definitions. The schema tests also compare the axis range and transform names with the native blueprint declarations.

Use the `piece_name` fragment for the name of a piece, its pin, a parameter or a resource. The saved schema must refer to the generated lists for derive writes, draw writes and draw reads. Each draw pass can write each buffer once and read each target once. Thus the lists use the buffer and target limits.

Use `layout_node_kind` and `layout_ratio_edit` for layout commands. An edit can request tabs or clear a ratio with null. The saved schema uses a separate tabs record and permits only numbers for a split ratio.

Use `piece_text_string` and `piece_ui_source` for the character limits of labels and UI scripts. JSON Schema counts Unicode code points. The runtime also enforces `piece_max_string_bytes` and `piece_ui_source_max` in `registry/limits.toml`. A character can need more than one UTF-8 byte. The saved schema gives both limits for each field.

Use the field defaults in `src/compute/programs/piece.h` for command help about omitted piece fields. The piece tests compare the help with the input, draw pass, manifest and pin declarations. The schema tests evaluate the byte counts for blueprints, panel arrays and manifests against the limits registry.

MkDocs generates the OpenAPI document for [Caliper API](../agents/http-api.md#post-v0commandsname) from the same expanded schemas as the command layer.

Follow these steps to add a minimal read or session command:

1. Append the row at the end of `registry/commands.toml`, and add its shared schema pieces to `[fragments]`.
2. Run `python3 tools/registry/registry.py --write` to update the outputs in [Generated Files and Manual Mirrors](code-conventions.md#generated-files-and-manual-mirrors). This step needs no build.
3. Implement the handler in a domain file under `src/core/session/` such as `session_catalog.cpp` or `session_blueprint.cpp`.
4. Bind the command inside `Session::Impl::bind_all()` in `src/core/session/session.cpp`.
5. Update any affected flag checks in `src/core/commands/tests/test_command_table.cpp` and permission checks in `src/core/commands/tests/test_permissions.cpp`.
6. Run `python3 tools/registry/registry.py --check` to verify the generated outputs.

## Transport and Agent Exposure

The table controls which commands agents can use. Check the [browser session](../agents/http-api.md#browser-session), viewer and widget permissions separately. Caliper MCP (`caliper-mcp`, `src/agent/mcp/`) exposes descriptors as Model Context Protocol tools, and `ApiServer` (`src/app/api/api_server.cpp`) serves them over Caliper API. Caliper AI (`caliper-agent`, `sdk/python/caliper/agent/tools.py`) derives tool definitions from `src/core/commands/command_table.json`, and an agent of the side chat (`src/app/builder/side_chat.cpp`) sends its calls through Caliper MCP.

## Specialized Command Categories

Specialized commands require hooks beyond the minimal workflow. This applies to blueprint edits, widget previews, host window calls, worker I/O, and deferred interpretability RPC.

<!-- by hand: The categories and their rules are guidance for an author. -->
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

The deferred interpretation commands are `run.eval` and the `feature`, `trace` and `patch` groups of the [MCP Command Reference](../reference/mcp-commands.md). They route through `interpretation_command()` in `src/core/session/intervene_commands.cpp`. The handler checks prompt length (4,096 UTF-8 bytes) and payload size (256 KiB), then calls `RunControl::interpret()`. A follow-up poll sends only `request_id` and sets `output.no_effect = true`, and the registry skips journal records and undo steps.

## Command Rules and Tool Order

For a rename, change `name` and add the old name to `former_names` of the same row. The key `since` gives the Caliper release of the rename.
A request, a saved permission rule, a journal event and a verb of Caliper CLI can then use the old name.
The command table on the wire and the MCP tools have only the new name.

The `callers` key of a row lists the limited callers of Caliper API that can send the command.
Add `viewer` for the viewer token or `session` for the browser session only when that caller needs the command.
Without the key, neither caller can send it. The `agents` key controls the right of an agent.

The internal Caliper Py binding in `sdk/python/caliper/agent/_commands_gen.py` supplies a request function for each row.
Its return type identifies the reply. A `Job[T]` receipt gives the job ID for a result of type `T`.

The internal Caliper JS binding in `sdk/js/commands.gen.ts` gives the arguments, the reply and the final value for each command.
The instrument page and its test server use the same types. A key without a value schema has the type `unknown` in TypeScript.

Caliper CLI gets each group, verb and argument flag from the compiled row.
Check the [session command](../reference/cli.md#session-commands) with `--help`.

Command names must match `group.verb` within 64 characters (`check_command_name()` in `src/core/commands/command.cpp`). The group matches `[a-z][a-z0-9]*`, and the verb matches `[a-z][a-z0-9_]*`. Four words are forbidden inside any command name: `mode`, `rule`, `permission`, and `allow`. The test `src/core/session/tests/test_agent_modes.cpp` enforces this ban, and no agent can alter permission modes or saved rules.

Schema property names in `args` and `result` must never contain secret words: `token`, `secret`, `password`, `api_key`, `apikey`, `authorization`, or `key`. `src/core/commands/tests/test_command_table.cpp` fails on any match outside the allowlist (`key`, `keys`, `positive_token`, `negative_token`). The validator in `src/core/commands/schema.cpp` checks the JSON Schema subset.
It accepts `type`, `properties`, `required`, `additionalProperties`, `anyOf`, `oneOf`, `items`, `minItems`, `maxItems`, `enum`, `minimum`, `maximum`, `minLength`, `maxLength`, `pattern`, `description`, `title` and `default`.
Each node has at most one type. Use `anyOf` for a choice of types.
Keep the description on the parent and the limits on each type.
Use `oneOf` when exactly one form can apply.
For example, a history command returns a complete move or a job ID.
All object schemas set `additionalProperties: false` unless their path appears in `command_table_open_paths()`.

In `sdk/python/caliper/agent/tools.py`, `choose_strict()` selects at most 20 strict tools (`MAX_STRICT_TOOLS = 20`, `MAX_STRICT_OPTIONAL = 24`, `MAX_STRICT_UNION = 16`). Selection places write commands (`mutates = true`) first and breaks ties by index in `src/core/commands/command_table.json`. Always append new rows at the end of `registry/commands.toml` to keep prior strict-tool assignments and prompt cache prefixes stable.

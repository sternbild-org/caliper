# Command Addition

The session registers the commands from `registry/commands.toml` and binds their handlers in `src/core/session/session.cpp`. A window action can enter the command queue directly.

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

1. Append the row to `registry/commands.toml`. Put shared schemas in `[fragments]`. For a new group, add its title and summary to `[groups]`.
2. Run `python3 tools/registry/registry.py --write` to update the outputs in [Generated Files and Manual Mirrors](code-conventions.md#generated-files-and-manual-mirrors). This step needs no build.
3. Declare the handler in `src/core/session/session_internal.h`. Implement it in the applicable source file, such as `src/core/session/session_catalog.cpp` or `src/core/session/session_blueprint.cpp`. Add each new source file to `src/core/session/CMakeLists.txt`.
4. Bind the command inside `Session::Impl::bind_all()` in `src/core/session/session.cpp`.
5. Check the flags in `src/core/commands/tests/test_command_table.cpp` and the permissions in `src/core/commands/tests/test_permissions.cpp`. For `agents = false`, update `kAgentExcludedCommands` in `src/core/commands/tests/agent_exposure.h`. If the command takes `instrument`, add its name to `takes_instrument()` in `src/core/commands/command.h`.
6. Run `python3 tools/registry/registry.py --check` to verify the generated outputs.

## Transport and Agent Exposure

The table controls which commands agents can use. Check the [browser session](../agents/http-api.md#browser-session), viewer and widget permissions separately. Caliper MCP (`caliper-mcp`, `src/agent/mcp/`) exposes descriptors as Model Context Protocol tools, and `ApiServer` (`src/app/api/api_server.cpp`) serves them over Caliper API. Caliper AI (`caliper-agent`, `sdk/python/caliper/agent/tools.py`) derives tool definitions from `src/core/commands/command_table.json`, and an agent of the side chat (`src/app/builder/side_chat.cpp`) sends its calls through Caliper MCP.

## Specialized Command Categories

Specialized commands require hooks beyond the minimal workflow. This applies to blueprint edits, widget previews, host window calls, worker I/O, and deferred interpretability RPC.

<!-- by hand: The categories and their rules are guidance for an author. -->
| Command Category | Primary Files | Behavioral Rule |
|---|---|---|
| Blueprint edits | `src/core/session/blueprint_edit.cpp`, `src/core/session/session.cpp` | Set `effect = "edit"` in `registry/commands.toml`. Update `is_blueprint_edit_command()` and `apply_blueprint_edit()`. Bind the command to `Impl::blueprint_edit`. |
| Widget-scoped commands | `src/core/commands/inline_chat_scopes.json`, `src/core/session/session_preview.cpp`, `src/core/session/session_permissions.cpp` | List under `targets`, require boolean `dry_run` for edits, and check scope in `Session::Impl::check_scope()` |
| Host-bound commands | `src/core/session/session.h`, `src/core/session/session.cpp`, `src/app/builder/app_session.cpp`, `src/core/session/approval_card.cpp` | Add a `SessionHost` method and implement it in `HostBinding`. Update `session_host_commands()` and `Session::set_host()`. Format the card text in `approval_what()`. |
| Worker commands | `src/core/session/command_jobs.h` | Prepare a job for slow I/O because the frame thread must remain available to draw. |
| Frame barriers | `registry/commands.toml` | Mark a command that needs [frame readback](data-flow-and-threads.md) with `barrier = true`. |
| Deferred interpretation RPC | `src/core/session/intervene_commands.cpp`, `src/core/session/run_control.h` | Submit via `interpretation_command()` and `RunControl::interpret()`, then poll with `request_id` only |
| Resource claims | `registry/commands.toml`, `src/core/session/claims.h` | Declare each resource that the command needs in the `claims` key of its row. A job waits behind the holder of the store writer or the workspace files, and an immediate command gets `command.busy`. No command waits for the history. The `job` field of the row says whether the command returns a job receipt. The registry gives `command.handler_failed` to a handler that starts a job for a row with `JobUse::never`, because the callers of that row read the result from the response. |

Blueprint-edit commands apply pure transforms to a copy of `blueprint::Blueprint`, validate the copy, and return a unified diff. Widget-scoped edits must stay outside `never` and `never_groups` in `src/core/commands/inline_chat_scopes.json`. `Session::Impl::check_scope()` in `src/core/session/session_preview.cpp` confines preview edits to the target panel or source. Commands that overwrite saved files or execute Python code register content-bound or Python approval checks in `src/core/session/session_permissions.cpp`.

The `run.eval` command and the `feature`, `trace` and `patch` groups use `interpretation_command()` in `src/core/session/intervene_commands.cpp`. The handler checks the size of the prompt and the JSON parameters. It calls `RunControl::interpret_with_binary()` for binary data and `RunControl::interpret()` for other requests.

For a poll, send only `request_id`. The handler sets `output.no_effect = true`. A poll adds no undo step. The journal records a `run.eval` poll from a chat agent, Caliper MCP or Caliper API. It records other polls only if `include_read_only` is set. See `record_request()` in `src/core/commands/registry.cpp`.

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

The registry generator in `tools/registry/registry_commands.py` permits only one type per node. Use `anyOf` for a choice of types.
Keep the description on the parent and the limits on each type.
Use `oneOf` when exactly one form can apply.
For example, a history command returns a complete move or a job ID.
Set `additionalProperties: false` for each object schema unless `command_table_open_paths()` in `src/core/commands/command_table.cpp` lists its path.

In `sdk/python/caliper/agent/tools.py`, `choose_strict()` applies `MAX_STRICT_TOOLS`, `MAX_STRICT_OPTIONAL` and `MAX_STRICT_UNION` to the selection of strict tools. Selection places write commands (`mutates = true`) first and breaks ties by index in `src/core/commands/command_table.json`. Append new rows to `registry/commands.toml` to preserve the order of the other commands. A new write command can displace a read command from the strict tools.

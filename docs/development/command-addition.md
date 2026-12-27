# Command Addition

The command table supplies the descriptors for Caliper MCP, Caliper API and Caliper AI. The session binds each command to its handler. The registry uses the descriptor to check arguments and permissions and to decide which changes enter the journal.

## Minimal Command Workflow

The command table in `registry/commands.toml` has one `[[commands]]` row per registered command. The table stores shared schema fragments in `[fragments]`. The comment at the top of the file explains each key of a row.

Follow these steps to add a minimal read or session command:

1. Append a row to `registry/commands.toml`. Add shared schema pieces to `[fragments]`. For a new group, add its title and summary to `[groups]`.
2. Run `python3 tools/registry/registry.py --write` to update the [generated files](code-conventions.md#generated-files-and-manual-mirrors) from `registry/commands.toml`. This step needs no build.
3. Declare the handler in `src/core/session/session_internal.h`. Implement it in the applicable module, such as `src/core/session/session_catalog.cpp` or `src/core/session/session_blueprint.cpp`. Register a new file in `src/core/session/CMakeLists.txt`.
4. Bind the command inside `Session::Impl::bind_all()` in `src/core/session/session.cpp`.
5. Update the applicable flag checks in `src/core/commands/tests/test_command_table.cpp` and permission checks in `src/core/commands/tests/test_permissions.cpp`. For `agents = false`, update `kAgentExcludedCommands` in `src/core/commands/tests/agent_exposure.h`. For an `instrument` argument, update `takes_instrument()` in `src/core/commands/command.h`.
6. Run `python3 tools/registry/registry.py --check` to verify the outputs of `registry/commands.toml`. Run the command and session suites. The cases in `src/core/session/tests/test_session.cpp` check the bindings.

## Transport and Agent Exposure

Check the [browser session](../agents/http-api.md#browser-session), viewer and widget permissions separately. Caliper MCP converts descriptors to tools in `src/agent/mcp/tools.cpp`. Caliper API serves the command table through `src/app/api/session_gateway.cpp`. Caliper AI derives tools from the descriptors in `sdk/python/caliper/agent/tools.py`. The side chat configures Caliper MCP in `src/app/builder/side_chat_agents.cpp`. Caliper AI can also call Caliper API directly through `sdk/python/caliper/agent/caliper_api.py`.

## Specialized Command Categories

Specialized commands require hooks beyond the minimal workflow. This applies to blueprint edits, widget previews, host window calls, worker I/O, and deferred interpretability RPC.

| Command Category | Primary Files | Behavioral Rule |
|---|---|---|
| Blueprint edits | `registry/commands.toml`, `src/core/session/blueprint_edit.cpp`, `src/core/session/session.cpp` | Set `effect = "edit"`. Update `is_blueprint_edit_command()` and `apply_blueprint_edit()`. Bind the command to `Impl::blueprint_edit`. |
| Widget-scoped commands | `src/core/commands/inline_chat_scopes.json`, `src/core/session/session_preview.cpp`, `src/core/session/session_permissions.cpp` | List under `targets`, require boolean `dry_run` for edits, and check scope in `Session::Impl::check_scope()` |
| Host-bound commands | `src/core/session/session.h`, `src/core/session/session.cpp`, `src/app/builder/app_session.cpp`, `src/core/session/approval_card.cpp` | Add and implement a `SessionHost` method. Update `session_host_commands()` and bind the method in `Session::set_host()`. Format card text in `approval_what()` if necessary. |
| Worker commands | `registry/commands.toml`, `src/core/session/command_jobs.h`, `src/core/session/session_catalog.cpp` | Set the `job` field. Follow the catalog handler and call `CommandJobs::prepare()` for slow I/O to keep the frame thread free. |
| Frame barriers | `registry/commands.toml` | Mark a command that needs [frame readback](data-flow-and-threads.md) with `barrier = true`. |
| Deferred interpretation RPC | `src/core/session/session.cpp`, `src/core/session/intervene_commands.cpp`, `src/core/session/run_control.h`, `sdk/python/caliper/_interpret_protocol.py`, `sdk/python/caliper/interp/_service.py` | Bind the command and define the producer method and parameters. Submit via `interpretation_command()` and `RunControl::interpret()`, then poll with `request_id` only. |
| Resource claims | `registry/commands.toml`, `src/core/session/claims.h` | Declare each resource that the command needs in the `claims` key of its row. A job waits behind the holder of the store writer or the workspace files, and an immediate command gets `command.busy`. No command waits for the history. The `job` field of the row says whether the command returns a job receipt. The registry gives `command.handler_failed` to a handler that starts a job for a row with `JobUse::never`, because the callers of that row read the result from the response. |

Blueprint-edit commands apply pure transforms to a copy of `blueprint::Blueprint`, validate the copy, and return a unified diff. Widget-scoped edits must stay outside `never` and `never_groups` in `src/core/commands/inline_chat_scopes.json`. `Session::Impl::check_scope()` in `src/core/session/session_preview.cpp` confines preview edits to the target panel or source. Commands that overwrite saved files or execute Python code register content-bound or Python approval checks in `src/core/session/session_permissions.cpp`.

The deferred interpretation commands include `run.eval` and the `feature`, `trace` and `patch` groups of the [MCP Command Reference](../reference/mcp-commands.md). They use `interpretation_command()` in `src/core/session/intervene_commands.cpp`. The handler checks the prompt and payload against the wire limits in `sdk/c/include/caliper/live_net.h`. A poll sets `output.no_effect = true` and adds no undo step. The registry in `src/core/commands/registry.cpp` can record the poll when the journal includes read-only requests.

## Command Rules and Tool Order

For a rename, change `name` in `registry/commands.toml`. Add the old name and its `since` release to `former_names` in the same row. Update the binding in `src/core/session/session.cpp` and any widget references in `src/core/commands/inline_chat_scopes.json`. Regenerate the outputs.
A request, a saved permission rule, a journal event and a verb of Caliper CLI can then use the old name.
The command table on the wire and the MCP tools have only the new name.

The `callers` key in `registry/commands.toml` lists the limited callers of Caliper API that can send the command.
Add `viewer` for the viewer token or `session` for the browser session only when that caller needs the command.
Without the key, neither caller can send it. The `agents` key controls the right of an agent.

The internal Caliper Py binding in `sdk/python/caliper/agent/_commands_gen.py` supplies a request function for each row.
Its return type identifies the reply. A `Job[T]` receipt gives the job ID for a result of type `T`.

The internal Caliper JS binding in `sdk/js/commands.gen.ts` gives the arguments, the reply and the final value for each command.
The instrument page and its test server use the same types. A key without a value schema has the type `unknown` in TypeScript.

Caliper CLI gets each group, verb and argument flag from the compiled row.
Check the [session command](../reference/cli.md#session-commands) with `caliper <group> <verb> --help`. The help code in `src/cli/cli_commands.cpp` reads the descriptor.

Command names must match `group.verb` within 64 characters (`check_command_name()` in `src/core/commands/command.cpp`). The group matches `[a-z][a-z0-9]*`, and the verb matches `[a-z][a-z0-9_]*`. Four words are forbidden inside any command name: `mode`, `rule`, `permission`, and `allow`. The test `src/core/session/tests/test_agent_modes.cpp` enforces this ban, and no agent can alter permission modes or saved rules.

Schema property names in `args` and `result` must never contain secret words: `token`, `secret`, `password`, `api_key`, `apikey`, `authorization`, or `key`. `src/core/commands/tests/test_command_table.cpp` fails on any match outside the allowlist (`key`, `keys`, `positive_token`, `negative_token`). The validator in `src/core/commands/schema.cpp` checks the JSON Schema subset.
It accepts `type`, `properties`, `required`, `additionalProperties`, `anyOf`, `oneOf`, `items`, `minItems`, `maxItems`, `enum`, `minimum`, `maximum`, `minLength`, `maxLength`, `pattern`, `description`, `title` and `default`.
The generator in `tools/registry/registry_commands.py` permits at most one type per node. Use `anyOf` for a choice of types.
Keep the description on the parent and the limits on each type.
Use `oneOf` when exactly one form can apply.
For example, a history command returns a complete move or a job ID.
All object schemas set `additionalProperties: false` unless their path appears in `command_table_open_paths()` in `src/core/commands/command_table.cpp`.

Caliper MCP reserves the group `tool` for local tools in `src/agent/mcp/tools.cpp`. In `sdk/python/caliper/agent/tools.py`, `choose_strict()` gives priority to commands with `mutates = true`. It uses the order in `src/core/commands/command_table.json` for ties. Append new rows to `registry/commands.toml` to preserve the relative order of existing tools. A new write command can displace a read command from the strict selection.

# Caliper AI

Caliper AI (`caliper-agent`) is Caliper's built-in Agent Client Protocol (ACP) agent, used inline for single-target ⌘K widget sessions and optionally in the side chat. This page defines the interface between Caliper App and Caliper AI in its widget role. It covers tool scope, preview behavior, and side chat use. [Agent Roles](agent-roles.md) explains both roles, [Caliper AI Setup](inline-chat-setup.md) covers setup, and [Caliper AI Conformance](inline-chat-conformance.md) tests a provider and model against widget tasks.

Three companion pages hold the rest of the reference. [Caliper AI Startup](inline-chat-startup.md) covers startup options, presets, model checks, and context limits. [Caliper AI Session Protocol](inline-chat-protocol.md) covers session startup, the context bundle, prompts, and answers. [Inline Prompt](inline-prompt.md) covers the ⌘K surface and settings.

## Tool Scope

One rule specifies the commands that a widget session can use. Caliper AI and Caliper App use the same rule. The source file is `src/core/commands/inline_chat_scopes.json`. The Python package installs it as `widget_scopes.json` beside the command table.

<!-- BEGIN generated schemas scopes -->
| Target | Reads | Edits |
|---|---|---|
| `panel` | `blueprint.get, blueprint.validate, catalog.describe, catalog.sample, panel.render` | `panel.patch, panel.remove, layout.place, source.add, source.patch` |
| `selection` | `blueprint.get, blueprint.validate, catalog.describe, catalog.sample, panel.render, data.query` | `source.add, panel.create, layout.place` |
| `dropped_file` | `blueprint.get, catalog.list, catalog.describe, catalog.sample, loader.describe, data.query` | `source.add, panel.create, layout.place` |
| `panel_property` | `blueprint.get, catalog.describe` | `panel.patch` |
| `source_property` | `blueprint.get, catalog.describe` | `source.patch` |
<!-- END generated schemas scopes -->

The agent applies this rule to the command table, not to a fixed list. A read must change nothing. An edit must accept a boolean `dry_run` and must not delete or overwrite saved data. The commands `blueprint.set_text`, `blueprint.new`, `blueprint.open`, `instrument.open`, `layout.set`, `layout.lock`, `data.import`, and all `history`, `instrument`, and `preview` commands never enter a scope. The command `panel.render` leaves the scope when the model lacks vision. The agent answers a call to any other command as an unknown tool, and the call never reaches the app.

A command whose descriptor in the command table sets `"agents": false` belongs to the user, and [Session-Only Commands](../reference/mcp-commands.md#session-only-commands) lists these commands. The agent offers none of these commands as a tool in any session, general or widget. If the model calls one anyway, the agent answers as for an unknown tool.

The agent client for Caliper API also refuses the call with `command.not_allowed` before it sends anything. That code matches the refusal code of the command layer. A table without the `agents` field opens every command to agents. To revert a change, the agent makes an ordinary edit, which gets the same review as its other edits.

Every call of a widget session carries `X-Caliper-Preview` with the session preview id. The agent sends every edit without `dry_run`, thus it applies to the preview and never to the open blueprint. The agent sends no permission request in a widget session, and it never begins, commits, or discards a preview. Only you commit it, with Accept.

## Side Chat Use

Caliper AI (`caliper-agent`) can run in the [Side Chat](side-chat.md) in its general role, either through the **Use Ollama** offer or as a custom agent. One example is a local model through the Ollama preset without an account or key. The side chat sends `session/new` with one Model Context Protocol server entry named `caliper`. That entry specifies Caliper MCP (`caliper-mcp`) with `--api-file <session connection file>`, and its token carries the origin `agent`.

The agent starts no external server process. It calls Caliper API directly through that file, thus its commands run with the origin `agent`. In Ask mode, edits of the open blueprint wait on approval cards unless a session rule or a saved rule permits them. Accept edits and Allow all can apply ordinary edits at once. When an edit needs review, the call returns an [approval ID](run-control-and-events.md#approval-events). The side chat shows a row for the card.

Caliper AI recognizes any Model Context Protocol entry named `caliper`, or any entry whose program is `caliper-mcp`. Without such an entry, a session uses `--api-file`.

A session whose entry names no usable `--api-file` (an absolute path) fails with -32602 and `data.code` `agent.no_session_api_file`. An HTTP server entry, which has no arguments, is one example. The agent does not fall back to `api.json`, because that token carries the origin `mcp`.

Each call of a Caliper command carries the command in `_meta.caliper.command` of its `tool_call` update, such as `{"caliper": {"command": "panel.create"}}`. As a result, the side chat shows the call under that command name and folds its approval into its row.

Caliper AI reports the ACP tool kind in `tool_call` updates and `session/request_permission` requests.
Only a command with the effect `read` has the kind `read`.
For example, `state.set` has the kind `edit` because it changes the session even without an undo step.

"""Render the command reference page from the command table.

The registry driver owns file access. These functions read only the supplied
tables and have no shared mutable state.
"""
from __future__ import annotations

import html
import json
from typing import Any

try:
    import registry_command_types as types
    import registry_commands
except ModuleNotFoundError:  # pragma: no cover - package import fallback
    from tools import registry_command_types as types
    from tools import registry_commands

Command = registry_commands.Command

REFERENCE_REL = "docs/reference/mcp-commands.md"


def md_cell(text: str) -> str:
    escaped = html.escape(" ".join(str(text).split()), quote=False)
    return escaped.replace("|", "\\|")


def _details(schema: dict[str, Any]) -> str:
    """Keep each constraint next to the type to which it applies."""
    for key in ("anyOf", "oneOf"):
        if key in schema:
            return " or ".join(_details(form) for form in schema[key])
    parts = [types.label(types.read(schema))]
    for key in ("minimum", "maximum", "minLength", "maxLength", "pattern", "minItems", "maxItems", "default"):
        if key in schema:
            parts.append(f"{key} `{json.dumps(schema[key], ensure_ascii=False)}`")
    return ", ".join(parts)


def _fields(schema: dict[str, Any], prefix: str = "$") -> list[str]:
    """Describe object keys, array members and the keys of a map."""
    rows = []
    for choice in ("anyOf", "oneOf"):
        for form in schema.get(choice, []):
            rows.extend(_fields(form, prefix))
    required = schema.get("required", [])
    fields = dict(schema.get("properties", {}))
    for key in required:
        fields.setdefault(key, {})
    if isinstance(schema.get("additionalProperties"), dict):
        fields["*"] = schema["additionalProperties"]
    for name, field in fields.items():
        path = f"{prefix}.{name}"
        need = "Required" if name in required else "Optional"
        description = md_cell(field.get("description", "")).replace("[", "&#91;").replace("]", "&#93;")
        rows.append(f"| `{path}` | {need} | {md_cell(_details(field))} | {description} |")
        rows.extend(_fields(field, path))
    if "items" in schema:
        item = schema["items"]
        path = prefix + "[*]"
        if set(item) - {"type", "properties", "required", "additionalProperties"}:
            rows.append(f"| `{path}` | Each item | {md_cell(_details(item))} | {md_cell(item.get('description', ''))} |")
        rows.extend(_fields(item, path))
    return rows


def _schema_table(schema: dict[str, Any]) -> list[str]:
    rows = _fields(schema)
    if rows:
        return ["| Key | Presence | Type and Limits | Description |", "|---|---|---|---|", *rows, ""]
    if schema.get("type") == "object" and schema.get("additionalProperties") is False:
        return ["No fields.", ""]
    return [md_cell(_details(schema)) + ".", ""]


def flags(command: Command) -> str:
    out = []
    if command.read_only:
        out.append("read-only")
    if command.mutates:
        out.append("mutates")
    if command.destructive:
        out.append("destructive")
    if command.frame_thread:
        out.append("frame-thread")
    if command.job != "never":
        out.append("job" if command.job == "always" else "job-by-step")
    if command.needs_approval:
        out.append("approval")
    if command.barrier:
        out.append("barrier")
    if "png_base64" in command.value_schema.get("properties", {}):
        out.append("png-image")
    return ", ".join(f"`{flag}`" for flag in out) if out else "None"


CALLER_NAMES = {"viewer": "Viewer token", "session": "Browser session"}


def callers(command: Command) -> str:
    """The person sends each command. The row states each other caller."""
    return ", ".join(["Person", *(["Agent"] if command.agents else []), *(CALLER_NAMES[c] for c in command.callers)])


def _section(command: Command) -> list[str]:
    tool = f" The MCP tool is `{command.tool_name}`." if command.agents else " The MCP server omits this command."
    lines = [
        f"### `{command.name}`", "", md_cell(command.brief) + tool, "",
        f"**Effect** `{command.effect}`", "",
        f"**Flags** {flags(command)}", "",
        f"**Callers** {callers(command)}", "",
        "**Summary**", "", md_cell(command.summary), "",
    ]
    if command.former_names:
        lines.extend(["Former names include " + ", ".join(f"`{f.name}`" for f in command.former_names) + ".", ""])
    if command.errors:
        lines.extend(["#### Codes in the Command Summary", "",
                      ", ".join(f"`{code}`" for code in command.errors), ""])
    lines.extend(["**Parameters**", "", *_schema_table(command.args), "**Result**", ""])
    if command.job == "always":
        lines.extend(["The reply gives a job ID. The job event supplies these fields.", ""])
    elif command.job == "by_step":
        lines.extend(["The reply gives these fields or a job ID. For a job, the event supplies the fields.", ""])
    else:
        lines.extend(["The reply supplies the result directly.", ""])
    if command.needs_approval:
        lines.extend(["The command can require approval. Use `approval.result` after the decision.", ""])
    return [*lines, *_schema_table(command.value_schema)]


def render_reference(data: dict[str, Any]) -> str:
    commands = registry_commands.build(data)
    groups = data["groups"]
    agent = [c for c in commands if c.agents]
    person = [c for c in commands if not c.agents]
    order = [group for group in groups if any(c.group == group for c in commands)]
    lines = [
        f"<!-- {registry_commands.BANNER} -->",
        "",
        "# MCP Command Reference",
        "",
        "The command table `registry/commands.toml` is the one source of each command.",
        "The script `tools/registry.py` generates this page from the command table.",
        "Continuous integration runs `python tools/registry.py --check` and fails when this page drifts from the command table.",
        "[Generated Files and Manual Mirrors](../development/code-conventions.md#generated-files-and-manual-mirrors) gives the commands that regenerate this page.",
        "",
        "## Tool Mapping and Execution",
        "",
        "The `caliper-mcp` server exposes every command with `agents: true` as one Model Context Protocol tool whose name replaces the first dot with an underscore.",
        "For example, `panel.create` becomes `panel_create`, while its MCP `title` keeps the dotted command name.",
        "Each declaration carries the command `brief`, the top-level `args` property types with `required`, and the `result` output schema.",
        "The local read-only `tool_schema` tool returns the full `summary`, flags, example, and nested `args` schema on demand.",
        "The server still validates every tool call against the full command `args` schema before dispatch.",
        "Commands that return `png_base64` (`capture_frame` and `panel_render`) return MCP `image/png` content alongside the JSON metadata.",
        "See [Caliper MCP](../agents/mcp-server.md) and [Caliper API](../agents/http-api.md) for transport, token, and approval rules.",
        "",
        "## Parameters and Results",
        "",
        "Each path starts at the argument or result object `$`. A dot separates keys. The suffix `[*]` selects list items. A map uses `.*`.",
        "A null or empty string on an optional argument counts as its absence when the schema excludes that value.",
        "For a job, the initial reply gives the positive integer `job`. Use `events.wait` with that ID to read the result.",
        "Only the caller and the person in the app can read the result. Keep the same connection for the complete request.",
        "",
        "The effect `read` gives the flag `read-only`. The MCP tool of such a command has the annotation `readOnlyHint: true`.",
        "The flag `mutates` identifies changes that the journal records for undo.",
        "The flag `destructive` indicates deletion, replacement or a Python loader.",
        "A command with `frame-thread` runs on the frame thread. A `barrier` requires a frame before the next command.",
        "The flag `png-image` indicates a PNG result.",
        "",
        "## Command Callers",
        "",
        "Each section names the callers that can send the command. The person sends each command with the session token.",
        "An agent sends each command that has an MCP tool. Two callers of [Caliper API](../agents/http-api.md) have only the commands of this table.",
        "Each other command from them gets the HTTP status 403.",
        "",
        "| Caller | Commands |",
        "|---|---|",
        *(f"| {CALLER_NAMES[caller]} | " + ", ".join(f"[`{c.name}`](#{c.name.replace('.', '')})" for c in commands
                                                 if caller in c.callers) + " |" for caller in registry_commands.CALLERS),
        "",
        "## Common Refusal Codes",
        "",
        "The command layer can return `command.unknown`, `command.invalid_args` and `command.invalid_invocation`.",
        "The code `command.needs_approval` gives an approval ID. The `approval` event reports the decision.",
        "Each section lists the codes in the command summary. Other failures are possible. See [Refusal Codes](refusal-codes.md).",
        "",
        "## Group Summary",
        "",
        f"The command table defines {len(commands)} commands across {len({c.group for c in commands})} groups: {len(agent)} MCP tools for agents "
        f"and {len(person)} session-only commands.",
        "",
        "| Group | Prefix | MCP Tools | Effects |",
        "|---|---|---:|---|",
    ]
    for group in order:
        items = [c for c in commands if c.group == group]
        effects = ", ".join(f"`{effect}`" for effect in sorted({c.effect for c in items}))
        lines.append(f"| {md_cell(groups[group]['title'])} | `{group}.*` | {sum(c.agents for c in items)} | {effects} |")
    lines.append("")
    for group in order:
        lines += [f"## {groups[group]['title']}", "", groups[group]["summary"], ""]
        for command in agent:
            if command.group == group:
                lines.extend(_section(command))
    if person:
        lines += [
            "## Session-Only Commands",
            "",
            "Commands with `agents: false` belong to the person.",
            "The `caliper-mcp` server omits them from `tools/list` and refuses them for `mcp` and `agent` origins.",
            "",
        ]
        for command in person:
            lines.extend(_section(command))
    return "\n".join(lines)

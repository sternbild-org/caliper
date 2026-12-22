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


def _fields(schema: dict[str, Any], *, with_default: bool) -> str:
    """The fields of an object schema, each with its type and whether it is required."""
    t = types.read(schema)
    if t.kind != "record":
        return md_cell(types.label(t))
    if not t.fields:
        return "Any keys" if t.extra else "None"
    items = []
    for f in t.fields:
        notes = [types.label(f.type), "required" if f.required else "optional"]
        default = schema["properties"][f.name].get("default")
        if with_default and default is not None:
            notes.append(f"default `{json.dumps(default)}`")
        items.append(f"`{f.name}` ({md_cell(', '.join(notes))})")
    return ", ".join(items)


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


def _row(command: Command, *, tool: bool) -> str:
    cells = [f"`{command.tool_name}`"] if tool else []
    cells += [
        f"`{command.name}`" + "".join(f"<br>Former name: `{f.name}`" for f in command.former_names),
        f"`{command.effect}`",
        flags(command),
        _fields(command.args, with_default=True),
        _fields(command.value_schema, with_default=False),
        ", ".join(f"`{code}`" for code in command.errors) or "None stated",
        md_cell(command.brief),
        md_cell(command.summary),
    ]
    return "| " + " | ".join(cells) + " |"


def render_reference(data: dict[str, Any]) -> str:
    commands = registry_commands.build(data)
    groups = data["groups"]
    agent = [c for c in commands if c.agents]
    person = [c for c in commands if not c.agents]
    order = [group for group in groups if any(c.group == group for c in agent)]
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
        "Each declaration carries the command `brief`, the generated `tool_args` declaration of the top-level arguments, and the `result` output schema.",
        "The declaration names one type per schema node, and an argument of more than one type is an `anyOf` of single types.",
        "The local read-only `tool_schema` tool returns the full `summary`, flags, example, and nested `args` schema on demand.",
        "The server still validates every tool call against the full command `args` schema before dispatch.",
        "Commands that return `png_base64` (`capture_frame` and `panel_render`) return MCP `image/png` content alongside the JSON metadata.",
        "See [Caliper MCP](../agents/mcp-server.md) and [Caliper API](../agents/http-api.md) for transport, token, and approval rules.",
        "",
        "## Table Columns",
        "",
        "The Parameters column gives each top-level argument with its type and states whether it is required or optional.",
        "A null on an optional argument counts as its absence, unless the type of the argument includes null.",
        "The Result column gives the top-level fields of the value that the command produces.",
        "The Flags column uses these words:",
        "",
        "- `read-only`: The effect of the command is `read`. The command changes nothing.",
        "- `mutates`: The command changes the workspace. The journal records it, and undo reverses it.",
        "- `destructive`: The command deletes or overwrites saved data, or runs a Python loader.",
        "- `frame-thread`: The command runs on the frame thread of Caliper App.",
        "- `job`: The response carries only a job ID, and the `done` event of that job carries the result. `job-by-step` marks a command that answers in either form.",
        "- `approval`: The command can return `command.needs_approval` with an approval ID at once. The `approval` event carries the decision, and `approval.result` reads the output.",
        "- `barrier`: The queue waits for a rendered frame before the next command.",
        "- `png-image`: The result holds a PNG image.",
        "",
        "The Errors column gives the refusal codes that the command table states for the command.",
        "The list is not complete, and [Refusal Codes](refusal-codes.md) gives each code.",
        "",
        "## Group Summary",
        "",
        f"The command table defines {len(commands)} commands across {len(order)} groups: {len(agent)} MCP tools for agents "
        f"and {len(person)} session-only commands.",
        "",
        "| Group | Prefix | MCP Tools | Effects |",
        "|---|---|---:|---|",
    ]
    for group in order:
        items = [c for c in agent if c.group == group]
        effects = ", ".join(f"`{effect}`" for effect in sorted({c.effect for c in items}))
        lines.append(f"| {md_cell(groups[group]['title'])} | `{group}.*` | {len(items)} | {effects} |")
    lines.append("")
    for group in order:
        lines += [
            f"## {groups[group]['title']}",
            "",
            groups[group]["summary"],
            "",
            "| MCP Tool | Command | Effect | Flags | Parameters | Result | Errors | Brief | Summary |",
            "|---|---|---|---|---|---|---|---|---|",
        ]
        lines += [_row(c, tool=True) for c in agent if c.group == group]
        lines.append("")
    if person:
        lines += [
            "## Session-Only Commands",
            "",
            "Commands with `agents: false` belong to the person: the history moves of the desktop application, the decision on a review card, which the browser session of Caliper Web also sends, and the side chat's conversation, which only the desktop application sends.",
            "The `caliper-mcp` server omits them from `tools/list` and refuses them for `mcp` and `agent` origins.",
            "",
            "| Command | Effect | Flags | Parameters | Result | Errors | Brief | Summary |",
            "|---|---|---|---|---|---|---|---|",
        ]
        lines += [_row(c, tool=False) for c in person]
        lines.append("")
    return "\n".join(lines)

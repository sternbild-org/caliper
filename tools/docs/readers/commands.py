"""Read agent tools in command table order. Reject groups with no agent tools."""

from pathlib import Path

from tools.docs.readers import Table
from tools.registry import registry, registry_commands


def read(name: str, root: Path) -> Table:
    kind, _, selection = name.partition(" ")
    groups = set(selection.split())
    if kind != "tools" or not groups:
        raise ValueError(f"unknown command table {name!r}")

    # The registry supplies the same names, visibility and briefs as Caliper MCP.
    commands = registry_commands.build(registry.load_registry(root, "commands"))
    tools = [command for command in commands if command.agents and command.group in groups]
    missing = groups.difference(command.group for command in tools)
    if missing:
        raise ValueError(f"no agent tools for {', '.join(sorted(missing))}")

    return Table(
        columns=("Tool", "Kind", "Purpose"),
        rows=[(tool.tool_name, tool.effect, tool.brief) for tool in tools],
        sources=(registry_commands.SOURCE_REL, "registry/events.toml", "registry/versions.toml", "registry/codes.toml"),
        code={"Tool", "Kind"},
    )

"""Read agent tools in command table order. Reject groups with no agent tools."""

import json
import tomllib
from pathlib import Path

from tools.docs.readers import Table
from tools.registry import registry_commands
from tools.registry.registry_commands import TABLE_JSON_REL


def arguments(root: Path, *names: str) -> dict[str, dict]:
    """Read the same expanded argument schemas as the command table."""
    with (root / registry_commands.SOURCE_REL).open("rb") as source:
        data = tomllib.load(source)
    if "defs" in data:
        commands = registry_commands.build(registry_commands.attach(root, data))
        return {command.name: command.args for command in commands if command.name in names}
    # The retired-term comparison also reads earlier trees with inline fields.
    return {row["name"]: json.loads(row["args"]) for row in data["commands"]
            if row["name"] in names}


def read(name: str, root: Path) -> Table:
    kind, _, selection = name.partition(" ")
    groups = set(selection.split())
    if kind != "tools" or not groups:
        raise ValueError(f"unknown command table {name!r}")

    # The generated rows include agent visibility and the complete approval text.
    commands = json.loads((root / TABLE_JSON_REL).read_text(encoding="utf-8"))["commands"]
    rows = []
    missing = groups.copy()
    for command in commands:
        # The tool name replaces the group separator with an underscore and keeps the full action.
        group, _, action = command["name"].partition(".")
        if group in groups and command["agents"]:
            rows.append((f"{group}_{action}", command["effect"], command["brief"]))
            missing.discard(group)
    if missing:
        raise ValueError(f"no agent tools for {', '.join(sorted(missing))}")

    return Table(("Tool", "Kind", "Purpose"), rows, [TABLE_JSON_REL], code={"Tool", "Kind"})

"""Read agent tools in command table order. Reject groups with no agent tools."""

import json
from pathlib import Path

from tools.docs.readers import Table
from tools.registry.registry_commands import TABLE_JSON_REL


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

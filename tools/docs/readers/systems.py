"""Bind platform comparisons to the same declarations as the reach check."""

from pathlib import Path

from tools.docs.readers import Table
from tools.registry.registry import load_registry
from tools.registry.registry_markdown import md_code


def read(name: str, root: Path) -> Table:
    rows = load_registry(root, "system_differences")["difference"]
    sources = ["registry/system_differences.toml"]
    if name == "behavior":
        return Table(
            ("Behavior", "macOS", "Linux", "Reason"),
            [(row["behavior"], row["mac"], row["linux"], row["detail"]) for row in rows],
            sources,
        )
    if name == "tests":
        def entries(row, key):
            return ", ".join(map(md_code, row.get(key, []))) or "—"

        return Table(
            ("Behavior", "Reason", "Shared Test", "macOS Only", "Linux Only"),
            [(row["behavior"], row["reason"], row.get("shared", "—"),
              entries(row, "mac_tests"), entries(row, "linux_tests")) for row in rows],
            sources, code={"Reason", "Shared Test"}, markup={"macOS Only", "Linux Only"},
        )
    raise ValueError(f"unknown system table {name!r}")

"""Bind platform comparisons to the same declarations as the reach check."""

from pathlib import Path

from tools.ci import system_differences as systems
from tools.docs.readers import Table, native_tables
from tools.registry.registry import load_registry
from tools.registry.registry_markdown import md_code


def read(name: str, root: Path) -> Table:
    rows = load_registry(root, "system_differences").get("difference", [])
    sources = ["registry/system_differences.toml"]
    if name.startswith("registrations "):
        # The marker selects the tests of this section. A port changes their system column.
        opened = systems.open_tests((root / systems.OPEN).read_text(encoding="utf-8"))
        exclusive = opened | systems.declared_tests(rows)
        mac, _, linux = systems.full_inventories(root)
        shared = set(mac["tests"]) & linux
        entries = name.split()[1:]
        if unknown := set(entries) - shared - exclusive.keys():
            raise ValueError(f"unknown CTest entries: {sorted(unknown)}")
        return Table(
            ("CTest Entry", "System"),
            [(test, exclusive.get(test, "macOS and Linux")) for test in entries],
            [*sources, systems.OPEN, "tools/ci/ctest-macos.gen.json", "tools/ci/ctest-release.gen.json",
             "tools/ci/ctest-clang.gen.json"], code={"CTest Entry"},
        )
    if name == "steps":
        steps, = [row["steps"] for row in rows if "steps" in row]
        mac, linux = "macOS · Metal", "Linux · Vulkan + CUDA"
        return Table(
            ("Step", mac, linux),
            [(step, values["mac"], values["linux"]) for step, values in steps.items()],
            sources, code={"Step"}, markup={mac, linux},
        )
    if name == "channels":
        # The public header supplies IDs, names and units. Only the sources differ.
        native = native_tables.read("system channels", root)
        channels, = [row["channels"] for row in rows if "channels" in row]
        if changed := channels.keys() ^ {key for key, _, _ in native.rows}:
            raise ValueError(f"system channel declarations differ: {sorted(changed)}")
        return Table(
            (*native.columns, "Linux Source", "macOS Source"),
            [(*item, channels[item[0]].get("linux", "—"), channels[item[0]].get("mac", "—"))
             for item in native.rows],
            [*native.sources, *sources], code=native.code, markup={"Units", "Linux Source", "macOS Source"},
        )
    if name.startswith("behavior "):
        behavior = name.removeprefix("behavior ")
        rows = [row for row in rows if row["behavior"] == behavior]
        if not rows:
            raise ValueError(f"unknown system behavior {behavior!r}")
        name = "behavior"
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

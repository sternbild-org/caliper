"""Bind preset declarations and CTest inventories to the jobs that select them."""

import json
from collections import defaultdict
from pathlib import Path

from tools.ci.check_reach import ctest_filters, presets, workflows
from tools.docs.readers import Table


def table(column, rows, sources):
    return Table(
        (column, "Job, Lane or Local Gate"),
        [(name, ", ".join(sorted(checks)) or "Unreached") for name, checks in sorted(rows.items())],
        sources, code={column},
    )


def release_gates(labels):
    """The inventory verifies the release preset. Hardware gates require their named device."""
    gates = set()
    if "acceptance" in labels:
        gates.add("Local real model (Linux)")
    if {"spark", "device"}.intersection(labels):
        gates.add("DGX Spark")
    return gates or {"Native release"}


def ctest_rows(root, steps, sources):
    inventories = {}
    for profile in ("release", "linux", "sender"):
        path = Path("tools/ci") / f"ctest-{profile}.gen.json"
        sources.add(path)
        inventories[profile] = json.loads((root / path).read_text(encoding="utf-8"))
        if not inventories[profile]["tests"]:
            raise ValueError(f"empty CTest inventory: {path}")

    rows = defaultdict(set)
    for name, labels in inventories["release"]["tests"].items():
        rows[name].update(release_gates(labels))

    for profile in ("linux", "sender"):
        inventory = inventories[profile]
        for name in inventory["tests"]:
            rows[name]
        filters = ctest_filters(steps, profile)
        if filters.keys() != inventory["selections"].keys():
            raise ValueError(f"stale CTest filters for {profile}. Regenerate the inventory")
        for flags, jobs in filters.items():
            for name in inventory["selections"][flags]:
                rows[name].update(jobs)
    return rows


def read(name: str, root: Path) -> Table:
    sources = set()
    steps = [(job, script) for job, _, script in workflows(root, sources)]
    if name == "presets":
        sources.add(Path("CMakePresets.json"))
        config = json.loads((root / "CMakePresets.json").read_text(encoding="utf-8"))
        rows = dict(presets(config, steps))
        column = "CMake Preset"
    elif name == "tests":
        rows = ctest_rows(root, steps, sources)
        column = "CTest Entry"
    else:
        raise ValueError(f"unknown reach table {name!r}")
    missing = sorted(key for key, jobs in rows.items() if not jobs)
    if missing:
        raise ValueError(f"no check reaches {', '.join(missing)}")
    return table(column, rows, sorted(sources))

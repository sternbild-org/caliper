"""Bind preset declarations and CTest inventories to the jobs that select them."""

import json
import re
import shlex
from collections import defaultdict
from pathlib import Path

from tools.ci.check_reach import presets, workflows
from tools.docs.readers import Table


def table(column, rows, sources):
    return Table(
        (column, "Job, Lane or Local Gate"),
        [(name, ", ".join(sorted(checks)) or "Unreached") for name, checks in sorted(rows.items())],
        sources, code={column},
    )


def selected(args, name, labels):
    """Apply the name and label expressions of a CTest invocation to its registrations."""
    for flag, values in (("-R", [name]), ("-E", [name]), ("-L", labels), ("-LE", labels)):
        if flag in args:
            pattern = args[args.index(flag) + 1]
            match = any(re.search(pattern, value) for value in values)
            if match != (flag in ("-R", "-L")):
                return False
    return True


def release_gates(labels):
    """The inventory verifies the release preset. Hardware gates require their named device."""
    gates = set()
    if "acceptance" in labels:
        gates.add("Local real model (Linux)")
    if {"spark", "device"}.intersection(labels):
        gates.add("DGX Spark")
    return gates or {"Native release"}


def test_rows(root, steps, sources):
    inventories = {}
    for profile in ("release", "linux", "sender"):
        path = Path("tools/ci") / f"ctest-{profile}.gen.json"
        sources.add(path)
        inventories[profile] = json.loads((root / path).read_text(encoding="utf-8"))["tests"]
        if not inventories[profile]:
            raise ValueError(f"empty CTest inventory: {path}")

    rows = defaultdict(set)
    for name, labels in inventories["release"].items():
        rows[name].update(release_gates(labels))

    for profile in ("linux", "sender"):
        registrations = inventories[profile]
        for name in registrations:
            rows[name]
        for job, script in steps:
            if job.split(" / ")[-1] != profile:
                continue
            for line in script.splitlines():
                if not line.strip().startswith("ctest "):
                    continue
                args = shlex.split(line, comments=True)
                for name, labels in registrations.items():
                    if selected(args, name, labels):
                        rows[name].add(job)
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
        rows = test_rows(root, steps, sources)
        column = "CTest Entry"
    else:
        raise ValueError(f"unknown reach table {name!r}")
    missing = sorted(key for key, jobs in rows.items() if not jobs)
    if missing:
        raise ValueError(f"no check reaches {', '.join(missing)}")
    return table(column, rows, sorted(sources))

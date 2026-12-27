"""Read active registry declarations for the tables in the guides."""

import tomllib
from fnmatch import fnmatchcase
from pathlib import Path

from tools.docs.readers import Table


def active(root, kind):
    source = f"registry/{kind}.toml"
    data = tomllib.loads((root / source).read_text(encoding="utf-8"))
    entries = data["limit" if kind == "limits" else "entries"]
    return source, {key: entry for key, entry in entries.items() if entry["status"] == "active"}


def read(name: str, root: Path) -> Table:
    kind, _, family = name.partition(" ")
    if not family:
        raise ValueError(f"unknown registry table {name!r}")

    if kind in ("codes", "cases"):
        # A code can have many copies. Its source identifies the check that owns it.
        source, entries = active(root, "codes")
        domain, _, owner = family.rpartition(" ")
        members = [(key, row) for key, row in entries.items()
                   if (not domain or key.startswith(domain + ".")) and fnmatchcase(row["source"], owner)]
        if kind == "cases":
            table = Table(("Code",), [(key,) for key, _ in members], [source], {"Code"})
        else:
            rows = [(key, row["summary"]) for key, row in members]
            table = Table(("Code", "Cause"), rows, [source], {"Code"})
    elif kind in ("limits", "env"):
        source, entries = active(root, kind)
        members = [(key, row) for key, row in entries.items() if key.startswith(family + "_")]
        if kind == "limits":
            rows = [(row["summary"], str(row["value"])) for _, row in members]
            table = Table(("Limit", "Value"), rows, [source])
        else:
            rows = [(key, row["summary"]) for key, row in members]
            table = Table(("Variable", "Effect"), rows, [source], {"Variable"})
    else:
        raise ValueError(f"unknown registry table {name!r}")
    if not table.rows:
        raise ValueError(f"{source}: no active entries for {family!r}")
    return table

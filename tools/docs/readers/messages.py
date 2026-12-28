"""Read Caliper Net wire constants. In-memory members do not declare JSON keys.

One Command Path item 14, Checked Input, supplies the missing message
declarations. Until then this reader checks only declared fields.
"""

import re
from itertools import groupby
from pathlib import Path

from tools.docs.readers import Table

HEADER = "sdk/c/include/caliper/live_net.h"


def number(symbol: str, value: str) -> int:
    if not re.fullmatch(r"(?:[0-9]+|0[xX][0-9a-fA-F]+)[uU]?", value):
        raise ValueError(f"{HEADER}: expected an integer literal for {symbol}, got {value!r}")
    return int(value.rstrip("uU"), 0)


def kinds(header: str) -> list[tuple[str, str]]:
    enum = re.search(r"typedef\s+enum\s+CaliperNetKind\s*\{([^}]*)\}", header)
    if not enum:
        raise ValueError(f"{HEADER}: missing CaliperNetKind")
    rows = []
    for entry in enum[1].strip().removesuffix(",").split(","):
        match = re.fullmatch(r"CALIPER_NET_KIND_(\w+)\s*=\s*(\S+)", entry.strip())
        if not match:
            raise ValueError(f"{HEADER}: invalid CaliperNetKind member {entry!r}")
        rows.append((match[1].capitalize(), str(number(*match.groups()))))
    return rows


def states(defines: dict[str, str], member: str) -> list[tuple[str]]:
    # The session and checkpoint groups share RUN_ but have different wire values.
    for run, group in groupby(defines, key=lambda key: key.startswith("RUN_")):
        names = list(group)
        if run and member in names:
            rows = []
            for key in names:
                value = re.fullmatch(r'"([^"]+)"', defines[key])
                if not value:
                    raise ValueError(f"{HEADER}: expected a string for {key}")
                rows.append((value[1],))
            return rows
    raise ValueError(f"{HEADER}: missing {member}")


def budgets(defines: dict[str, str]) -> list[tuple[str, str]]:
    # Match each numeric budget by its declared quantity, even if the pairs move.
    defaults = {k.removeprefix("DEFAULT_"): number(k, v) for k, v in defines.items()
                if k.startswith("DEFAULT_MAX_")}
    limits = {k.removeprefix("LIMIT_"): number(k, v) for k, v in defines.items()
              if k.startswith("LIMIT_MAX_")}
    unmatched = defaults.keys() ^ limits.keys()
    if unmatched:
        raise ValueError(f"{HEADER}: incomplete budget for {sorted(unmatched)}")
    return [(f"{value:,}", f"{limits[key]:,}") for key, value in defaults.items()]


def read(name: str, root: Path) -> Table:
    source = (root / HEADER).read_text(encoding="utf-8")
    # Only declarations supply wire values. Examples in comments can also look like directives.
    header = re.sub(r"/\*.*?\*/|//[^\n]*", "", source, flags=re.S)
    defines = {}
    for line in header.splitlines():
        macro = re.fullmatch(r"\s*#\s*define\s+CALIPER_NET_(\w+)\s+(.+)", line)
        if macro:
            defines[macro[1]] = macro[2].strip()

    if name == "connections" or name == "states":
        rows = states(defines, "RUN_LIVE" if name == "connections" else "RUN_NONE")
        return Table(("State",), rows, [HEADER], code={"State"})
    if name == "kinds":
        return Table(("Kind", "Id"), kinds(header), [HEADER])
    if name == "extensions":
        rows = [(key.removeprefix("KIND_").capitalize(), str(number(key, value)))
                for key, value in defines.items() if key.startswith("KIND_")]
        columns = ("Kind", "Id")
    elif name == "flags":
        rows = [(f"CALIPER_NET_{key}", str(number(key, value)))
                for key, value in defines.items() if key.startswith("SNAP_")]
        columns = ("Flag", "Value")
    elif name == "budgets":
        rows = budgets(defines)
        columns = ("Default", "Limit")
    else:
        raise ValueError(f"unknown message table {name!r}")
    if not rows:
        raise ValueError(f"{HEADER}: no declarations for {name}")
    return Table(columns, rows, [HEADER], code={"Flag"} if name == "flags" else ())

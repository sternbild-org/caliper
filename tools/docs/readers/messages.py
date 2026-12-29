"""Read Caliper Net constants and the keys declared by Caliper Py messages.

One Command Path item 14, Checked Input, supplies the missing message
declarations. Field names do not establish when the sender includes a key.
"""

import ast
import re
from itertools import groupby
from pathlib import Path

from tools.docs.readers import Table
from tools.registry.registry_markdown import md_code

HEADER = "sdk/c/include/caliper/live_net.h"
PYTHON = "sdk/python/caliper/_wire_messages.py"
CONTROLS = "sdk/python/caliper/_wire_controls.py"


def number(symbol: str, value: str) -> int:
    if not re.fullmatch(r"(?:[0-9]+|0[xX][0-9a-fA-F]+)[uU]?", value):
        raise ValueError(f"{HEADER}: expected an integer literal for {symbol}, got {value!r}")
    return int(value.rstrip("uU"), 0)


def enum_members(header: str, name: str, prefix: str) -> list[tuple[str, int]]:
    enum = re.search(rf"typedef\s+enum\s+{name}\s*\{{([^}}]*)\}}", header)
    if not enum:
        raise ValueError(f"{HEADER}: missing {name}")
    rows = []
    for entry in enum[1].strip().removesuffix(",").split(","):
        match = re.fullmatch(rf"CALIPER_NET_{prefix}_(\w+)\s*=\s*(\S+)", entry.strip())
        if not match:
            raise ValueError(f"{HEADER}: invalid {name} member {entry!r}")
        rows.append((match[1], number(*match.groups())))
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


def declared_fields(module: ast.Module, name: str) -> list[str]:
    """Read only annotated fields of a module-level class, without its message ID."""
    for node in module.body:
        if isinstance(node, ast.ClassDef) and node.name == name:
            return [field.target.id for field in node.body if isinstance(field, ast.AnnAssign)
                    and isinstance(field.target, ast.Name) and field.target.id != "TYPE"]
    raise ValueError(f"missing declaration of {name}")


def message_keys(root: Path, name: str) -> Table:
    source = CONTROLS if name in {"Control", "ControlReply", "Selection"} else PYTHON
    module = ast.parse((root / source).read_text(encoding="utf-8"), filename=source)
    keys = declared_fields(module, name)
    if name == "Ping":
        # PONG must echo the same fields. It inherits them from PING.
        pong = next((c for c in module.body if isinstance(c, ast.ClassDef) and c.name == "Pong"), None)
        if not pong or [ast.unparse(b) for b in pong.bases] != ["Ping"] or declared_fields(module, "Pong"):
            raise ValueError(f"{PYTHON}: Pong must inherit the Ping fields")
    elif name == "Series":
        keys = keys[:keys.index("values")]  # The first section follows the base metadata.
    elif name == "Snapshot":
        # Omit the two payload sections and the extensions after the base point fields.
        keys = [key for key in keys[:keys.index("colors")] if key not in {"data", "aux"}]
    elif name == "Control":
        # The interpretation extension and the input section have separate descriptions.
        keys.remove("interpretation")
        keys.remove("eval_section")
    elif name == "ControlReply":
        keys.remove("result")  # The interpretation extension adds the result.

    if "timelines" in keys:
        keys.remove("timelines")  # The timeline list belongs to 3.2.

    # The reference groups the error context and the two ends of a range.
    cells = list(map(md_code, keys))
    if name == "Error":
        start = keys.index("request_id")
        cells[start:] = [", ".join(cells[start:])]
    elif name == "Snapshot":
        start = keys.index("vmin")
        cells[start:start + 2] = [", ".join(cells[start:start + 2])]
    return Table(("Key",), [(cell,) for cell in cells], [source])


def read(name: str, root: Path) -> Table:
    if name.startswith("keys "):
        return message_keys(root, name.removeprefix("keys "))
    source = (root / HEADER).read_text(encoding="utf-8")
    header = re.sub(r"/\*.*?\*/|//[^\n]*", "", source, flags=re.S)
    defines = {}
    for line in header.splitlines():
        macro = re.fullmatch(r"\s*#\s*define\s+CALIPER_NET_(\w+)\s+(.+)", line)
        if macro:
            defines[macro[1]] = macro[2].strip()

    if name == "connections" or name == "states":
        rows = states(defines, "RUN_LIVE" if name == "connections" else "RUN_NONE")
        return Table(("State",), rows, [HEADER], code={"State"})
    if name == "types":
        members = enum_members(header, "CaliperNetMessageType", "MSG")
        rows = [(f"0x{value:04x}", key.lower()) for key, value in members]
        return Table(("Id", "Name"), rows, [HEADER], code={"Id", "Name"})
    if name == "kinds":
        members = enum_members(header, "CaliperNetKind", "KIND")
        return Table(("Kind", "Id"), [(k.capitalize(), str(v)) for k, v in members], [HEADER])
    if name == "detail-limits":
        keys = ("MAX_DETAIL_ITEMS", "MAX_DETAIL_FIELDS", "DETAIL_TEXT_MAX")
        rows = [(str(number(key, defines.get(key, ""))),) for key in keys]
        return Table(("Maximum",), rows, [HEADER])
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

"""Read the registry declarations and the public guides' copies of their limits."""

import json
import re
import tomllib
from fnmatch import fnmatchcase
from pathlib import Path

from tools.docs.generate_piece_reference import SCHEMA_REL
from tools.docs.readers import Table
from tools.registry import registry as program

CPP_HEADER = "sdk/cpp/include/caliper/caliper.hpp"


def active(root, kind):
    source = f"registry/{kind}.toml"
    data = tomllib.loads((root / source).read_text(encoding="utf-8"))
    entries = data["limit" if kind == "limits" else "entries"]
    return source, {key: entry for key, entry in entries.items() if entry["status"] == "active"}


def targets(root):
    rows = []
    for name in program.resolve_registries(root):
        handler = program.HANDLERS[name]
        outputs = (*handler.full_targets, *handler.block_targets)
        # Several blocks of a registry can share the same output file.
        for path in dict.fromkeys(target.rel for target in outputs):
            rows.append((f"registry/{name}.toml", path))
    return Table(("Registry", "Output"), rows, ["tools/registry/registry.py"], {"Registry", "Output"})


def schema(root):
    source, versions = active(root, "versions")
    data = json.loads((root / SCHEMA_REL).read_text(encoding="utf-8"))
    version = data["properties"]["caliper_blueprint"]["const"]
    matches = [row["value"] for row in versions.values()
               if any(copy["file"] == SCHEMA_REL for copy in row.get("copies", ()))]
    if matches != [version]:
        raise ValueError(f"{source}: expected one format version that matches {SCHEMA_REL}")
    return Table(("Schema File", "Format Version"), [(Path(SCHEMA_REL).name, str(version))],
                 [source, SCHEMA_REL], {"Schema File"})


def codes(root, kind, family):
    # A code can have many copies. Its source identifies the check that owns it.
    source, entries = active(root, "codes")
    domain, _, owner = family.rpartition(" ")
    members = [(key, row) for key, row in entries.items()
               if (not domain or key.startswith(domain + ".")) and fnmatchcase(row["source"], owner)]
    if kind == "cases":
        return Table(("Code",), [(key,) for key, _ in members], [source], {"Code"})
    rows = [(key, row["summary"]) for key, row in members]
    return Table(("Code", "Cause"), rows, [source], {"Code"})


def limit_value(entry):
    if "value" in entry:
        value = str(entry["value"])
    else:
        rule = entry["derive"]
        parameters = ", ".join(f"{k}={v}" for k, v in rule.items() if k != "rule")
        value = f"{rule['rule']} ({parameters})"
    if "floor" in entry:
        value += f", floor {entry['floor']}"
    return value


def limits(root, kind, family):
    source, entries = active(root, "limits")
    if kind == "copies" or "/" in family:
        members = [(key, row) for key, row in entries.items()
                   if any(copy["file"] == family for copy in row.get("copies", ()))]
    else:
        members = [(key, row) for key, row in entries.items() if key.startswith(family + "_")]
    if kind == "settings":
        # File groups span families. Keep their complete identifiers for lookup.
        if "/" in family:
            rows = [(key, limit_value(row)) for key, row in members]
            return Table(("Setting", "Value"), rows, [source], {"Setting"})
        rows = [(key.removeprefix(family + "_").replace("_", " ").capitalize(), limit_value(row))
                for key, row in members]
        return Table(("Setting", "Value"), rows, [source])
    rows = [(row["summary"], limit_value(row)) for _, row in members]
    return Table(("Limit", "Value"), rows, [source])


def inputs(root, pin):
    name, _, version = pin.partition("@")
    if not name.isidentifier() or not version.isdecimal():
        raise ValueError(f"invalid piece pin {pin!r}")
    source = f"src/compute/programs/library/pieces/{name}/{version}/piece.toml"
    piece = tomllib.loads((root / source).read_text(encoding="utf-8"))
    if (piece["name"], piece["version"]) != (name, int(version)):
        raise ValueError(f"{source}: expected {pin}")
    rows = []
    for field in piece["inputs"]:
        low, high = field["rank_min"], field["rank_max"]
        rank = str(low) if low == high else f"{low} to {high}"
        rows.append((field["name"], field["dtype"], rank, field["title"]))
    return Table(("Input", "Type", "Rank", "Title and Dimensions"), rows, [source], {"Input", "Type"})


def cpp(root, struct):
    header = (root / CPP_HEADER).read_text(encoding="utf-8")
    if not struct:
        # Show the declared initializer, including unevaluated C++ expressions.
        rows = re.findall(r"^constexpr\s+\w+\s+(k(?:Default|Series)\w+)\s*=\s*([^;]+);", header, re.M)
        return Table(("Constant", "Value"), rows, [CPP_HEADER], {"Constant", "Value"})

    if not struct.isidentifier() or not struct.endswith("Options"):
        raise ValueError(f"invalid options type {struct!r}")
    body = header.partition(f"struct {struct} {{")[2].partition("};")[0]
    rows = []
    for line in body.splitlines():
        field = line.partition("//")[0].strip()
        if not field:
            continue
        declaration, _, default = field.removesuffix(";").partition("=")
        field_type, key = declaration.rsplit(None, 1)
        if not field.endswith(";") or not key.isidentifier():
            raise ValueError(f"{CPP_HEADER}: unsupported field {field!r}")
        if not default:
            if field_type.startswith("std::optional<"):
                default = "unset"
            elif field_type == "std::string" or field_type.startswith(("std::vector<", "std::map<")):
                default = "empty"
            else:
                raise ValueError(f"{CPP_HEADER}: no default for {field!r}")
        rows.append((key, field_type, default.strip()))
    columns = ("Field", "Type", "Default")
    return Table(columns, rows, [CPP_HEADER], columns)


def read(name: str, root: Path) -> Table:
    kind, _, family = name.partition(" ")
    if name == "targets":
        table = targets(root)
    elif name == "resources":
        source = "src/agent/mcp/resources.h"
        header = (root / source).read_text(encoding="utf-8")
        declarations = re.findall(
            r'^constexpr const char\* \w+Uri(?:Prefix)? = "([^"]+)";', header, re.M)
        table = Table(("URI or Prefix",), [(uri,) for uri in declarations], [source], {"URI or Prefix"})
    elif name == "schema":
        table = schema(root)
    elif name == "constants":
        table = cpp(root, "")
    elif not family:
        raise ValueError(f"unknown registry table {name!r}")
    elif kind == "options":
        table = cpp(root, family)
    elif kind == "inputs":
        table = inputs(root, family)
    elif kind in ("codes", "cases"):
        table = codes(root, kind, family)
    elif kind in ("limits", "settings", "copies"):
        table = limits(root, kind, family)
    elif kind == "env":
        source, entries = active(root, kind)
        rows = [(key, row["summary"]) for key, row in entries.items() if key.startswith(family + "_")]
        table = Table(("Variable", "Effect"), rows, [source], {"Variable"})
    else:
        raise ValueError(f"unknown registry table {name!r}")
    if not table.rows:
        raise ValueError(f"{table.sources[0]}: no declarations for {name!r}")
    return table

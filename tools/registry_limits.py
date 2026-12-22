"""Render product limits for the modules that use them.

The registry owns the data. These functions have no mutable state and reject
invalid targets before the registry writes any files.
"""

from __future__ import annotations

from collections import defaultdict
import json
from pathlib import PurePosixPath
import re

if __package__:
    from .registry_binding import cpp_const_name
else:
    from registry_binding import cpp_const_name

CPP = "src/protocol/limits.gen.h"
SDK = "sdk/cpp/include/caliper/limits.gen.hpp"
PYTHON = "sdk/python/caliper/_limits_gen.py"
WEB = "web/src/limits.gen.ts"
TABLES = (CPP, SDK, PYTHON, WEB)
UNITS = {
    "s": ("Seconds", ""),
    "ms": ("Milliseconds", ", std::milli"),
    "us": ("Microseconds", ", std::micro"),
    "ns": ("Nanoseconds", ", std::nano"),
}


def table(file):
    if file.endswith(".py"):
        return PYTHON
    if file.endswith(".ts"):
        return WEB
    if file.startswith("sdk/cpp/include/"):
        return SDK
    if file.endswith((".cc", ".cpp", ".h", ".hpp", ".mm", ".inc")):
        return CPP
    raise ValueError(f"{file}: unsupported limit consumer")


def reference(file, key):
    target = table(file)
    if target == PYTHON:
        return f"_limits.{key.upper()}"
    if target == WEB:
        return f"limits.{key.upper()}"
    namespace = "caliper_sdk_limits" if target == SDK else "caliper_limits"
    return f"{namespace}::{cpp_const_name(key)}"


def markers(file, section=""):
    prefix = {".cpp": "//", ".mm": "//", ".h": "//", ".py": "#"}[
        PurePosixPath(file).suffix
    ]
    label = "generated " + (section + " " if section else "") + "limits"
    if file.endswith(".h"):
        return f"/* BEGIN {label} */", f"/* END {label} */"
    return f"{prefix} BEGIN {label}", f"{prefix} END {label}"


def entries(data):
    for key, row in data["limit"].items():
        for binding in row.get("bindings", []):
            if isinstance(binding, dict) and binding.keys() in ({"file", "field"}, {"file", "field", "unit"}):
                field = binding["field"]
                if row.get("derive", {}).get("rule") in ("derived", "exponential_backoff"):
                    value = row["derive"].get(field)
                    if type(value) not in (float, int):
                        raise ValueError(f"{key}: expected a numeric parameter {field}")
                elif row["class"] != "memory_budget":
                    raise ValueError(f"{key}: budget parameters need a memory budget")
                elif field == "share":
                    value = row["derive"].get(field)
                    if not isinstance(value, float) or not 0 < value <= 1:
                        raise ValueError(f"{key}: expected a fractional memory share")
                elif field in ("floor_bytes", "floor_mb"):
                    amount, unit = row["floor"].split()
                    scale = (
                        {"MiB": 1 << 20, "GiB": 1 << 30}
                        if field == "floor_bytes"
                        else {"MB": 1}
                    )
                    if unit not in scale or not amount.isdecimal():
                        raise ValueError(f"{key}: invalid floor for {field}")
                    value = int(amount) * scale[unit]
                else:
                    raise ValueError(f"{key}: unknown budget parameter {field}")
                parameter = {"status": row["status"], "value": value}
                if "unit" in binding:
                    parameter["unit"] = binding["unit"]
                yield key + "_" + field, parameter, binding["file"]
            else:
                yield key, row, binding


def validate_unit(key, row):
    if "unit" in row and (
        not isinstance(row["unit"], str) or row["unit"] not in UNITS
        or type(row.get("value")) not in (int, float)
    ):
        raise ValueError(f"{key}: expected a numeric duration with a known unit")


def validate(data, validate_path):
    names = set()
    for key, row, binding in entries(data):
        validate_unit(key, row)
        if row["status"] != "active" or "value" not in row:
            raise ValueError(f"{key}: only an active value can supply a binding")
        if isinstance(binding, str):
            file = validate_path(key, binding)
            ident = table(file), reference(file, key)
            if file in TABLES:
                raise ValueError(f"{key}: a generated table cannot consume itself")
        elif isinstance(binding, dict) and binding.keys() in (
            {"file", "name"},
            {"file", "name", "section"},
            {"file", "name", "section", "comment"},
            {"file", "name", "section", "doc", "suffix"},
        ):
            file = validate_path(key, binding["file"])
            if "section" in binding and not re.fullmatch(
                r"[a-zA-Z0-9_]+", binding["section"]
            ):
                raise ValueError(f"{key}: invalid section name")
            if "comment" in binding and (
                not file.endswith(".h") or not isinstance(binding["comment"], str)
                or "*/" in binding["comment"] or "\n" in binding["comment"]
            ):
                raise ValueError(f"{key}: invalid macro comment")
            if "doc" in binding and (
                not file.endswith(".h") or not isinstance(binding["doc"], str)
                or "*/" in binding["doc"] or "\n" in binding["doc"]
                or binding["suffix"] not in ("", "u", "ull")
            ):
                raise ValueError(f"{key}: invalid documented macro")
            name = binding["name"]
            if not isinstance(name, str) or not re.fullmatch("[A-Z][A-Z0-9_]*", name):
                raise ValueError(f"{key}: invalid local constant name")
            if not file.endswith((".cpp", ".mm", ".h", ".py")):
                raise ValueError(f"{key}: unsupported local limit table in {file}")
            ident = file, name
        else:
            raise ValueError(f"{key}: expected a source path or an inline binding")
        if (file, ident) in names:
            raise ValueError(f"{key}: duplicate binding in {file}")
        names.add((file, ident))


def cpp_definition(name, value, unit):
    if not unit:
        return f"constexpr auto {name} = {json.dumps(value)};"
    # The supported targets use a signed 32-bit int. A nanosecond count
    # can exceed INT_MAX. Fractional seconds must keep their precision.
    rep = "double" if isinstance(value, float) else "int"
    if rep == "int" and not -(1 << 31) <= value < (1 << 31):
        rep = "long long"
    return f"constexpr std::chrono::duration<{rep}{UNITS[unit][1]}> {name}{{{value}}};"


def render(data, target, banner):
    lines = [("# " if target == PYTHON else "// ") + banner]
    if target in (CPP, SDK):
        namespace = "caliper_sdk_limits" if target == SDK else "caliper_limits"
        lines.extend(["#pragma once", "", "#include <chrono>", "", f"namespace {namespace} {{"])
    symbols = {}
    for key, row, file in entries(data):
        if not isinstance(file, str) or table(file) != target:
            continue
        name = reference(file, key).split(".")[-1].split("::")[-1]
        item = (key, row["value"], row.get("unit"))
        if symbols.setdefault(name, item) != item:
            raise ValueError(f"{target}: duplicate symbol {name}")
    units = sorted({unit for _, _, unit in symbols.values() if unit})
    if target == PYTHON and units:
        if "ms" in units and "s" in units:
            lines.append("from datetime import timedelta")
        lines.extend(["from typing import NewType", ""])
        for unit in units:
            name = UNITS[unit][0]
            lines.append(f'{name} = NewType("{name}", float)')
        lines.append("")
        if "ms" in units and "s" in units:
            lines.extend([
                "",
                "def seconds(value: Milliseconds) -> Seconds:",
                "    return Seconds(timedelta(milliseconds=value).total_seconds())",
                "",
                "",
            ])
    if target == WEB and units:
        for unit in units:
            name = UNITS[unit][0]
            lines.append(f"export type {name} = number & {{ readonly unit: '{unit}' }};")
        lines.append("")
    for name, (_, value, unit) in sorted(symbols.items()):
        if target == PYTHON:
            expr = f"{UNITS[unit][0]}({value!r})" if unit else repr(value)
            lines.append(f"{name} = {expr}")
        elif target == WEB:
            suffix = f" as {UNITS[unit][0]}" if unit else ""
            lines.append(f"export const {name} = {json.dumps(value)}{suffix};")
        else:
            lines.append("inline " + cpp_definition(name, value, unit))
    if target in (CPP, SDK):
        lines.append(f"}}  // namespace {namespace}")
    return "\n".join(lines) + "\n"


def blocks(data):
    """Standalone headers, scripts cannot import a package table."""
    groups = defaultdict(list)
    for key, row, binding in entries(data):
        if not isinstance(binding, dict):
            continue
        file = binding["file"]
        name = binding["name"]
        value = row["value"]
        if file.endswith(".cpp") and binding.get("section") == "json":
            # Adjacent literals preserve the command schemas as constant strings.
            line = f'#define {name} "{json.dumps(value)}"'
        elif file.endswith((".cpp", ".mm")):
            line = "static " + cpp_definition(name, value, row.get("unit"))
        elif file.endswith(".h"):
            suffix = binding.get("suffix", "u" if isinstance(value, int) else "")
            line = f"#define {name:<32} {value}{suffix}"
            if doc := binding.get("doc"):
                line = f"/** {doc} */\n{line}"
            if comment := binding.get("comment"):
                line = f"{line:<54} /* {comment} */"
        else:
            line = f"{name} = {json.dumps(value)}"
        groups[file, binding.get("section", "")].append(line)
    for (file, section), lines in groups.items():
        yield file, *markers(file, section), "\n".join(lines) + "\n"

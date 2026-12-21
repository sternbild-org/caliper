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
    prefix = {".cpp": "//", ".mm": "//", ".h": "//", ".py": "#", ".luau": "--"}[
        PurePosixPath(file).suffix
    ]
    label = "generated " + (section + " " if section else "") + "limits"
    return f"{prefix} BEGIN {label}", f"{prefix} END {label}"


def entries(data):
    for key, row in data["limit"].items():
        for binding in row.get("bindings", []):
            if isinstance(binding, dict) and binding.keys() == {"file", "field"}:
                field = binding["field"]
                if row["class"] != "memory_budget":
                    raise ValueError(f"{key}: budget parameters need a memory budget")
                if field == "share":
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
                yield (
                    key + "_" + field,
                    {"status": row["status"], "value": value},
                    binding["file"],
                )
            else:
                yield key, row, binding


def validate(data, validate_path):
    names = set()
    for key, row, binding in entries(data):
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
        ):
            file = validate_path(key, binding["file"])
            if "section" in binding and not re.fullmatch(
                r"[a-zA-Z0-9_]+", binding["section"]
            ):
                raise ValueError(f"{key}: invalid section name")
            name = binding["name"]
            if not isinstance(name, str) or not re.fullmatch("[A-Z][A-Z0-9_]*", name):
                raise ValueError(f"{key}: invalid local constant name")
            if not file.endswith((".cpp", ".mm", ".h", ".py", ".luau")):
                raise ValueError(f"{key}: unsupported local limit table in {file}")
            ident = file, name
        else:
            raise ValueError(f"{key}: expected a source path or an inline binding")
        if (file, ident) in names:
            raise ValueError(f"{key}: duplicate binding in {file}")
        names.add((file, ident))


def render(data, target, banner):
    lines = [("# " if target == PYTHON else "// ") + banner]
    if target in (CPP, SDK):
        namespace = "caliper_sdk_limits" if target == SDK else "caliper_limits"
        lines.extend(["#pragma once", "", f"namespace {namespace} {{"])
    symbols = {}
    for key, row, file in entries(data):
        if not isinstance(file, str) or table(file) != target:
            continue
        name = reference(file, key).split(".")[-1].split("::")[-1]
        item = (key, row["value"])
        if symbols.setdefault(name, item) != item:
            raise ValueError(f"{target}: duplicate symbol {name}")
    for name, (_, value) in sorted(symbols.items()):
        if target == PYTHON:
            lines.append(f"{name} = {value!r}")
        elif target == WEB:
            lines.append(f"export const {name} = {json.dumps(value)};")
        else:
            lines.append(f"inline constexpr auto {name} = {json.dumps(value)};")
    if target in (CPP, SDK):
        lines.append(f"}}  // namespace {namespace}")
    return "\n".join(lines) + "\n"


def blocks(data):
    """Standalone headers, scripts and Luau pieces cannot import a package table."""
    groups = defaultdict(list)
    for key, row, binding in entries(data):
        if not isinstance(binding, dict):
            continue
        file = binding["file"]
        name = binding["name"]
        value = row["value"]
        if file.endswith((".cpp", ".mm")):
            line = f"static constexpr auto {name} = {json.dumps(value)};"
        elif file.endswith(".h"):
            suffix = "u" if isinstance(value, int) else ""
            line = f"#define {name} {value}{suffix}"
        else:
            prefix = "local " if file.endswith(".luau") else ""
            line = f"{prefix}{name} = {json.dumps(value)}"
        groups[file, binding.get("section", "")].append(line)
    for (file, section), lines in groups.items():
        yield file, *markers(file, section), "\n".join(lines) + "\n"


def piece_pins(root, data, outputs):
    """Refresh pins for the standalone MNIST UI pieces that embed limit tables.

    Follow piece_hash in pieces.cpp. These pieces have only the UI manifest
    and ui.luau. A piece with other files or manifest defaults must use the
    full canonicalizer.
    """
    import hashlib
    import tomllib

    demo = root / "examples/mnist"
    changes = {}
    for file, *_ in blocks(data):
        if not file.startswith("examples/mnist/pieces/") or not file.endswith(
            "/ui.luau"
        ):
            continue
        path = root / file
        manifest = path.with_name("piece.toml")
        doc = tomllib.loads(manifest.read_text(encoding="utf-8"))
        old = doc.pop("hash")
        if doc.keys() != {"name", "version", "description", "ui"} or doc[
            "ui"
        ].keys() != {"frame_ms"}:
            raise ValueError(f"{file}: expected a standalone UI piece")
        source = outputs[file] if file in outputs else path.read_text(encoding="utf-8")
        body = source.encode("utf-8")
        header = json.dumps(
            doc, ensure_ascii=False, separators=(",", ":"), sort_keys=True
        )
        payload = (
            f"caliper-piece/1\n{header}\n--- ui.luau {len(body)}\n".encode("utf-8")
            + body
        )
        new = "sha256:" + hashlib.sha256(payload).hexdigest()
        if old != new:
            changes[old] = new
    if not changes:
        return {}
    result = {}
    paths = [
        *demo.glob("pieces/*/*/piece.toml"),
        *demo.glob("instruments/*/*.blueprint.toml"),
        root / "src/runtime/blueprint_runtime/tests/test_stroke_evidence.cpp",
    ]
    for path in paths:
        if not path.is_file():
            continue
        text = path.read_text(encoding="utf-8")
        updated = re.sub(
            r"sha256:[0-9a-f]{64}", lambda m: changes.get(m[0], m[0]), text
        )
        if text != updated:
            result[path.relative_to(root).as_posix()] = updated
    return result

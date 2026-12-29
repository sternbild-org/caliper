"""Read public module types from the Luau declarations that define the UI API.

The backend header supplies the area defaults and the frame guard declares the step limit.
"""

import re
from pathlib import Path

from tools.boundaries.check_test_design import CPP_STRING
from tools.boundaries.native_source import strip_comments
from tools.docs.generate_piece_reference import UI_DEFS_REL
from tools.docs.readers import Table

BACKEND = "src/runtime/interface_engine/ui_backend.h"
FRAME_GUARD = "src/runtime/interface_engine/ui_frame_guard.cpp"


def record_fields(record: str) -> dict[str, str]:
    fields = {}
    body = record.strip().removeprefix("{").removesuffix("}")
    for line in body.strip().splitlines():
        field = re.fullmatch(r"(?:read )?(\w+): (.+)", line.strip().removesuffix(","))
        if not field:
            raise ValueError(f"{UI_DEFS_REL}: invalid field {line!r}")
        fields[field[1]] = field[2]
    return fields


def area_options(record: str, header: str) -> Table:
    options = re.search(r"struct\s+UiAreaOptions\s*\{([^}]*)\};", strip_comments(header))
    if not options:
        raise ValueError(f"{BACKEND}: missing UiAreaOptions")
    defaults = {}
    for line in options[1].strip().removesuffix(";").split(";"):
        field = re.fullmatch(r"\S+\s+(\w+)\s*=\s*(true|false|-?\d+(?:\.\d+)?f?)", line.strip())
        empty = re.fullmatch(r"std::optional<[^>]+>\s+(\w+)", line.strip())
        if field:
            defaults[field[1]] = field[2].removesuffix("f").removesuffix(".0")
        elif empty:
            # A disengaged optional has no value in the Luau table.
            defaults[empty[1]] = "nil"
        else:
            raise ValueError(f"{BACKEND}: unknown area default {line.strip()!r}")
    fields = record_fields(record)
    if fields.keys() != defaults.keys():
        raise ValueError(f"AreaOpts and UiAreaOptions differ: {sorted(fields.keys() ^ defaults.keys())}")
    rows = [(name, kind, defaults[name]) for name, kind in fields.items()]
    columns = ("Option", "Type", "Default")
    return Table(columns, rows, (UI_DEFS_REL, BACKEND), code=columns)


def modules(text: str, records: dict[str, str]) -> dict[str, dict[str, str]]:
    """Resolve inline and named module types before any Markdown formatting."""
    result = {}
    for module, declaration in re.findall(r"^declare (\w+): (\{\n.*?^\}|\w+)$", text, re.M | re.S):
        body = records.get(declaration, declaration).strip()
        if not body.startswith("{") or not body.endswith("}"):
            raise ValueError(f"{UI_DEFS_REL}: missing module type {declaration!r}")
        # A field can span several lines, including overloads and callback types.
        fields = re.findall(r"^    (?:read )?(\w+): (.*?)(?=^    (?:read )?\w+:|\Z)", body[1:-1], re.M | re.S)
        if not fields:
            raise ValueError(f"{UI_DEFS_REL}: empty module {module!r}")
        result[module] = {key: " ".join(value.strip().removesuffix(",").split()) for key, value in fields}
    return result


def selected(items: dict, span: str):
    """A selector names one declaration or an inclusive range in source order."""
    start, separator, end = span.partition("..")
    keys = list(items)
    first, last = keys.index(start), keys.index(end if separator else start)
    if last < first:
        raise ValueError(f"reversed declaration range {span!r}")
    return keys[first:last + 1]


def call(name: str, signature: str) -> str:
    """Keep the guide's call notation with optional arguments and return types."""
    if signature.startswith("(("):
        # An intersection wraps each overload. A callable field can itself be optional.
        if signature.endswith(")?"):
            name += "?"
            signature = signature[:-1]
        signature = signature[1:-1]
    inputs, result = signature.rsplit(" -> ", 1)
    if not inputs.startswith("(") or not inputs.endswith(")"):
        raise ValueError(f"{UI_DEFS_REL}: invalid signature for {name}: {signature}")
    args = []
    for parameter in inputs[1:-1].strip().split(", "):
        if parameter:
            arg, kind = parameter.split(": ", 1)
            args.append(arg + ("?" if kind.endswith("?") else ""))
    returns = "" if result == "()" else " -> " + result
    return f"{name}({', '.join(args)}){returns}"


def member(module: str, field: str, signature: str) -> str:
    if "->" not in signature:
        return field
    return " or ".join(call(f"{module}.{field}", sig) for sig in signature.split(" & "))


def source_views(declarations, records):
    """The slot replaces tensor data directly or a pair of scene coordinate arrays."""
    for module, fields in declarations.items():
        for field, signature in fields.items():
            name = f"{module}.{field}"
            for overload in signature.split(" & "):
                if "source: string | TensorData" in overload:
                    yield name, call(name, overload)
                options = re.fullmatch(r"\(id: string, opts: (\w+)\) -> \(\)", overload)
                if options:
                    fields_by_name = record_fields(records[options[1]])
                    if {"xs", "ys"} <= fields_by_name.keys() and fields_by_name.get("source") == "string?":
                        yield name, f"{name}(id, opts: {options[1]})"


def read(name: str, root: Path) -> Table:
    if name == "step-limit":
        source = strip_comments((root / FRAME_GUARD).read_text(encoding="utf-8"))
        # Stop at the first nested scope so a function local cannot supply the limit.
        limit = re.search(r"^namespace\s*\{[^{}]*?\bconstexpr\s+std::uint64_t\s+"
                          r"(synchronous_limit)\s*=\s*(0|[1-9]\d*)\s*;", CPP_STRING.sub("", source), re.M)
        if not limit:
            raise ValueError(f"{FRAME_GUARD}: missing or invalid synchronous_limit")
        return Table(("Guard", "Limit"), [(limit[1], f"{int(limit[2]):,}")], (FRAME_GUARD,), code={"Guard"})

    text = (root / UI_DEFS_REL).read_text(encoding="utf-8")
    records = dict(re.findall(r"^export type (\w+) = (.*?)(?=^export type |^declare |\Z)", text, re.M | re.S))
    named = dict(re.findall(r"^declare (\w+): (\w+)$", text, re.M))
    if name == "area":
        return area_options(records["AreaOpts"], (root / BACKEND).read_text(encoding="utf-8"))
    if name == "types":
        # Furniture modules and their DEFAULTS are globals, not argument or result types.
        module_records = set(named.values())
        for module in named.values():
            module_records.update(re.findall(r"\bDEFAULTS: (\w+)", records[module]))
        rows = [(key, " ".join(value.split()).replace(", }", " }"))
                for key, value in records.items() if key not in module_records]
        if not rows:
            raise ValueError(f"{UI_DEFS_REL}: no exported UI types")
        return Table(("Type Name", "Fields"), rows, (UI_DEFS_REL,), code={"Type Name", "Fields"})

    declarations = modules(text, records)
    operation, _, span = name.partition(" ")
    rows = []
    if operation == "calls":
        columns = ("Module", "Function Signature")
        rows = [(module, member(module, field, sig)) for module in selected(declarations, span)
                for field, sig in declarations[module].items()]
    elif operation == "functions":
        columns = ("Function", "Signature")
        module, _, subset = span.partition(".")
        if module not in declarations:
            raise ValueError(f"{UI_DEFS_REL}: unknown module {module!r}")
        fields = declarations[module]
        rows = [(f"{module}.{field}", member(module, field, fields[field]))
                for field in (selected(fields, subset) if subset else fields)]
    elif name == "views":
        columns = ("Function", "Source-Bound Signature")
        rows = list(source_views(declarations, records))
    elif operation == "members":
        columns = ("Module", "Members and Signatures")
        rows.append(("ctx", ", ".join(f"ctx.{key}" for key in record_fields(records["UiContext"]))))
        for module in selected(declarations, span):
            rows.append((module, ", ".join(member(module, key, sig) for key, sig in declarations[module].items())))
    elif name == "furniture":
        columns = ("Module", "Function Signatures")
        for module in named:
            rows.append((module, ", ".join(member(module, key, sig) for key, sig in declarations[module].items()
                                           if "->" in sig)))
    else:
        raise ValueError(f"unknown UI table {name!r}")
    if not rows:
        raise ValueError(f"{UI_DEFS_REL}: no declarations for {name!r}")
    return Table(columns, rows, (UI_DEFS_REL,), code=columns)

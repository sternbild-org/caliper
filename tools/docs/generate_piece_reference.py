#!/usr/bin/env python3
"""Generate or verify the piece reference, UI call card and bundled WGSL layouts.

Reads:
  - src/runtime/interface_engine/ui_defs.d.luau
  - tools/colors/shared_colors.json
  - src/compute/programs/piece.h
  - src/compute/programs/pieces.h
  - src/compute/programs/library/pieces/*/1/piece.toml
  - src/compute/programs/piece_checks.cpp
  - registry/limits.toml
  - src/core/blueprint/schema/caliper-blueprint-v4.schema.json

In --check mode (the default), fails when any source cannot be parsed, when
piece_checks.cpp emits an undocumented check code, or when
docs/reference/piece-format.md or docs/reference/ui-call-card.md is out of date.

Usage:
  generate_piece_reference.py [--root <repo_root>] [--check | --write]
"""

from __future__ import annotations

import argparse
import difflib
import json
import pathlib
import re
import sys
import tomllib

# A direct script call needs the checkout root to import the shared Markdown formatter.
if str(pathlib.Path(__file__).resolve().parents[2]) not in sys.path:
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2]))
from tools.boundaries.native_source import strip_comments  # noqa: E402
from tools.colors import shared_colors  # noqa: E402
from tools.registry.registry_markdown import md_cell as text_cell  # noqa: E402
from tools.registry.registry_markdown import md_code  # noqa: E402
from tools.shaders import piece_layouts  # noqa: E402

PIECE_H_REL = "src/compute/programs/piece.h"
PIECES_H_REL = "src/compute/programs/pieces.h"
CODES_H_REL = "src/protocol/caliper_codes.gen.h"
CHECKS_CPP_REL = "src/compute/programs/piece_checks.cpp"
LIMITS_REL = "registry/limits.toml"
SCHEMA_REL = "src/core/blueprint/schema/caliper-blueprint-v4.schema.json"
OUTPUT_REL = "docs/reference/piece-format.md"
UI_DEFS_REL = "src/runtime/interface_engine/ui_defs.d.luau"
CALL_CARD_REL = "docs/reference/ui-call-card.md"

CONSTANT_RE = re.compile(
    r"^\s*inline constexpr\s+[A-Za-z0-9_:]+\s+(k[A-Za-z0-9_]+)\s*=[^;]+;(?:\s*//\s*(.*))?$"
)
CODE_RE = re.compile(
    r'^\s*inline constexpr const char\*\s+(k[A-Za-z0-9_]+)\s*=\s*'
    r'(?:"([^"]+)"|(?:(?:::)?caliper_codes::(k[A-Za-z0-9_]+)));(?:\s*//\s*(.*))?$'
)
CODES_GEN_RE = re.compile(
    r'^\s*inline constexpr (?:const char\*|char)\s+(k[A-Za-z0-9_]+)(?:\[\])?\s*=\s*"([^"]+)";(?:\s*//.*)?$'
)
ENUM_RE = re.compile(r"^\s*enum\s+class\s+(\w+)\s*\{([^{}]*)\}\s*;", re.M)
FAIL_CALL_RE = re.compile(r"\bfail\(\s*(k[A-Za-z0-9_]+)\b")


def md_cell(text: str) -> str:
    return text_cell(text).replace("[", "\\[").replace("]", "\\]")


def eval_cpp_expr(expr: str) -> str:
    cleaned = expr.strip().replace("'", "")
    m_shift = re.fullmatch(r"(\d+)(?:u|ull|ul)?\s*<<\s*(\d+)", cleaned)
    if m_shift:
        val = int(m_shift.group(1)) << int(m_shift.group(2))
        if val % (1 << 20) == 0:
            return "%s (%d MiB)" % ("{:,}".format(val), val >> 20)
        return "{:,}".format(val)
    m_int = re.fullmatch(r"(\d+)(?:u|ull|ul)?", cleaned)
    if m_int:
        return "{:,}".format(int(m_int.group(1)))
    m_flt = re.fullmatch(r"([0-9]+\.[0-9]+)", cleaned)
    if m_flt:
        return m_flt.group(1)
    return cleaned


def piece_limits(root: pathlib.Path, header: str, defs: dict) -> tuple[dict[str, str], str]:
    """Use the fixed limits whose copy declarations name a piece constant."""
    with (root / LIMITS_REL).open("rb") as source:
        entries = tomllib.load(source)["limit"]
    limits: dict[str, str] = {}
    for key, entry in entries.items():
        if entry["status"] != "active" or "derive" in entry:
            continue
        for copy in entry.get("copies", ()):
            if copy["file"] not in (PIECE_H_REL, PIECES_H_REL):
                continue
            symbol = re.search(r"k[A-Z]\w+", copy["pattern"])
            if not symbol:
                raise ValueError(f"{LIMITS_REL}: missing constant for {key}")
            if "value" not in entry:
                raise ValueError(f"{LIMITS_REL}: missing value for {key}")
            name, value = symbol[0], entry["value"]
            # The page shows frame budgets in milliseconds and whole MiB beside byte counts.
            display = f"{value:,}"
            if name.startswith("kFrameMs"):
                display = str(float(value))
            elif name.endswith("BytesMax") or name == "kSampleBytes":
                mib, remainder = divmod(value, 1 << 20)
                if not remainder:
                    display += f" ({mib} MiB)"
            if name in limits and limits[name] != display:
                raise ValueError(f"{LIMITS_REL}: {name} has both {limits[name]} and {display}")
            limits[name] = display

    limits["kDescriptionMax"] = str(defs["piece"]["properties"]["description"]["maxLength"])
    # The history budget has a floor. Only the header sets the cap for one piece.
    cap = re.search(r"^inline constexpr std::uint64_t kPublishedBytesMax = ([^;]+);", header, re.M)
    if not cap:
        raise ValueError(f"{PIECE_H_REL}: missing kPublishedBytesMax")
    limits["kPublishedBytesMax"] = eval_cpp_expr(cap[1])
    if "kMaxSelected" not in limits:
        raise ValueError(f"{LIMITS_REL}: missing kMaxSelected")
    selected = limits.pop("kMaxSelected")
    return limits, selected


def limit_rows(text: str, values: dict[str, str]) -> list[tuple[str, str, str]]:
    """Keep the header order and purpose notes. The registry and schema supply the fixed values."""
    notes: dict[str, str] = {}
    in_limits = False
    pending_comment: list[str] = []
    for line in text.splitlines():
        if "namespace piece_limits {" in line:
            in_limits = True
            pending_comment.clear()
            continue
        if in_limits and line.strip().startswith("}"):
            in_limits = False
            continue
        if in_limits:
            stripped = line.strip()
            if stripped.startswith("//"):
                pending_comment.append(stripped[2:].strip())
                continue
            m = CONSTANT_RE.match(line)
            if m:
                note = (m.group(2) or "").strip()
                if not note and pending_comment:
                    note = " ".join(pending_comment)
                notes[m.group(1)] = note
                pending_comment.clear()
            elif not stripped:
                pending_comment.clear()

    if notes.keys() != values.keys():
        raise ValueError(f"{PIECE_H_REL} and {LIMITS_REL} differ: {sorted(notes.keys() ^ values.keys())}")
    return [(name, values[name], note) for name, note in notes.items()]


def native_enums(header: str) -> list[tuple[str, list[str]]]:
    enums: list[tuple[str, list[str]]] = []
    for m in ENUM_RE.finditer(header):
        ename = m.group(1)
        members = [x.strip() for x in m.group(2).split(",") if x.strip()]
        members = ["inline" if x == "inline_piece" else x for x in members]
        enums.append((ename, members))
    return enums


def manifest_types(
    header: str, defs: dict, names: list[str],
) -> tuple[dict[str, list[str]], list[tuple[str, list[str]]]]:
    files = re.search(r"^inline constexpr std::array<const char\*,\s*\d+> kPieceFiles\{([^}]+)\};", header, re.M)
    if not files:
        raise ValueError(f"{PIECE_H_REL}: missing kPieceFiles")
    dtype = defs["piece_input"]["properties"]["dtype"]["pattern"]
    choices = re.match(r"\^\((\w+(?:\|\w+)*)\)", dtype)
    if not choices:
        raise ValueError(f"{SCHEMA_REL}: unsupported piece input dtype pattern {dtype}")
    formats = defs["piece_resource"]["properties"]["format"].get("enum")
    if not formats:
        raise ValueError(f"{SCHEMA_REL}: missing choices for piece_resource.format")
    arrays = {
        "kPieceFiles": re.findall(r'"([^"]+)"', files[1]),
        "kTensorDtypes": choices[1].split("|"),
        "kTextureFormats": formats,
    }

    # The schema calls the pin field "from" and carries the manifest spelling of inline.
    draw = defs["piece_draw"]["properties"]
    draw_pass = defs["piece_draw_pass"]["properties"]
    fields = {
        "InputKind": defs["piece_input"]["properties"]["kind"],
        "ParamType": defs["piece_param"]["properties"]["type"],
        "PieceFrom": defs["program_instance"]["properties"]["piece"]["properties"]["from"],
        "ResourceKind": defs["piece_resource"]["properties"]["kind"],
        "PassKind": draw_pass["kind"],
        "DrawTopology": draw_pass["topology"],
        "DrawBlend": draw_pass["blend"],
        "DrawDepth": draw_pass["depth"],
        "CameraMode": draw["camera"],
        "BufferReset": draw["buffers"]["items"]["properties"]["reset"],
        "TextAlign": draw["text"]["properties"]["align"],
    }
    if len(names) != len(fields) or set(names) != fields.keys():
        raise ValueError(f"{PIECE_H_REL} types {names} differ from {SCHEMA_REL} fields {list(fields)}")
    for name, field in fields.items():
        if not field.get("enum"):
            raise ValueError(f"{SCHEMA_REL}: missing choices for {name}")
    return arrays, [(name, fields[name]["enum"]) for name in names]


def parse_codes_gen_h(text: str) -> dict[str, str]:
    mapping: dict[str, str] = {}
    for line in text.splitlines():
        m = CODES_GEN_RE.match(line)
        if m:
            mapping[m.group(1)] = m.group(2)
    return mapping


def parse_pieces_h(
    text: str,
    codes_map: dict[str, str] | None = None,
    *,
    selected: str | None = None,
) -> tuple[list[tuple[str, str, str]], list[tuple[str, str, str]]]:
    codes: list[tuple[str, str, str]] = []
    bindings: list[tuple[str, str, str]] = []
    unresolved: list[str] = []
    resolved_map: dict[str, str] | None = codes_map
    pending_comment: list[str] = []
    in_bindings = False
    for line in text.splitlines():
        stripped = line.strip()
        if "bind groups of a composed module" in stripped:
            in_bindings = True
            pending_comment.clear()
            continue
        if in_bindings and stripped.startswith("// ----"):
            in_bindings = False
        if stripped.startswith("//") and not stripped.startswith("// ----"):
            pending_comment.append(stripped[2:].strip())
            continue
        cm = CODE_RE.match(line)
        if cm:
            note = (cm.group(4) or "").strip()
            if not note and pending_comment:
                note = " ".join(pending_comment)
            code_lit = cm.group(2)
            code_ref = cm.group(3)
            if code_lit is not None:
                code_val = code_lit
            else:
                if resolved_map is None:
                    default_codes_h = pathlib.Path(__file__).resolve().parents[2] / CODES_H_REL
                    if default_codes_h.is_file():
                        resolved_map = parse_codes_gen_h(default_codes_h.read_text(encoding="utf-8"))
                    else:
                        resolved_map = {}
                if code_ref in resolved_map:
                    code_val = resolved_map[code_ref]
                else:
                    unresolved.append("caliper_codes::%s" % code_ref)
                    pending_comment.clear()
                    continue
            codes.append((cm.group(1), code_val, note))
            pending_comment.clear()
            continue
        if in_bindings:
            lm = CONSTANT_RE.match(line)
            if lm:
                name, note = lm.group(1), (lm.group(2) or "").strip()
                if name == "kMaxSelected":
                    if selected is None:
                        raise ValueError(f"{LIMITS_REL}: missing {name}")
                    value = selected
                else:
                    value = eval_cpp_expr(line.split("=", 1)[1].split(";", 1)[0])
                bindings.append((name, value, note))
                pending_comment.clear()
                continue
        if not stripped:
            pending_comment.clear()
    if unresolved:
        raise ValueError(
            "unresolved code constant(s): %s (check %s)"
            % (", ".join(unresolved), CODES_H_REL)
        )
    if selected is not None and not any(name == "kMaxSelected" for name, _, _ in bindings):
        raise ValueError("missing kMaxSelected")
    return codes, bindings


def format_schema_type(prop: dict) -> str:
    if "$ref" in prop:
        return md_code(prop["$ref"].split("/")[-1])
    t = prop.get("type")
    if isinstance(t, list):
        t_str = md_cell(" | ".join(md_code(x) for x in t))
    elif isinstance(t, str):
        if t == "array":
            items = prop.get("items", {})
            if "$ref" in items:
                t_str = "array of " + md_code(items["$ref"].split("/")[-1])
            elif "type" in items:
                t_str = "array of " + md_code(items["type"])
            else:
                t_str = "array"
        else:
            t_str = md_code(t)
    else:
        t_str = "object"
    return t_str


def format_schema_constraints(prop: dict) -> str:
    parts: list[str] = []
    if "enum" in prop:
        parts.append("enum: " + ", ".join(md_code(v) for v in prop["enum"]))
    if "pattern" in prop:
        parts.append("pattern " + md_code(prop["pattern"]))
    for rule in prop.get("allOf", []):
        if "pattern" in rule:
            parts.append("pattern " + md_code(rule["pattern"]))
    if "minimum" in prop and "maximum" in prop:
        parts.append("range `%s` to `%s`" % (prop["minimum"], prop["maximum"]))
    elif "exclusiveMinimum" in prop and "maximum" in prop:
        parts.append("above `%s` to `%s`" % (prop["exclusiveMinimum"], prop["maximum"]))
    elif "minimum" in prop:
        parts.append("min `%s`" % prop["minimum"])
    elif "exclusiveMinimum" in prop:
        parts.append("above `%s`" % prop["exclusiveMinimum"])
    elif "maximum" in prop:
        parts.append("max `%s`" % prop["maximum"])
    if "minLength" in prop and "maxLength" in prop:
        parts.append("length `%s` to `%s`" % (prop["minLength"], prop["maxLength"]))
    elif "maxLength" in prop:
        parts.append("max length `%s`" % prop["maxLength"])
    if "minItems" in prop and "maxItems" in prop:
        parts.append("items `%s` to `%s`" % (prop["minItems"], prop["maxItems"]))
    elif "maxItems" in prop:
        parts.append("max items `%s`" % prop["maxItems"])
    items = prop.get("items")
    if isinstance(items, dict):
        if "pattern" in items:
            parts.append("item pattern " + md_code(items["pattern"]))
        elif "maxLength" in items:
            parts.append("item max length `%s`" % items["maxLength"])
    if "description" in prop:
        parts.append(str(prop["description"]).rstrip("."))
    return md_cell("; ".join(parts)) if parts else "None"


SCHEMA_SECTIONS = [
    ("piece", "Manifest Root Keys", "Top-level keys in `piece.toml` or an inline `[[piece]]` table."),
    ("piece_input", "Input Table Keys", "Keys of each `[[inputs]]` entry for derive tensors and draw buffer inputs."),
    ("piece_param", "Parameter Table Keys", "Keys of each `[[params]]` entry in the generated `Params` uniform struct."),
    ("piece_resource", "Resource Table Keys", "Keys of each `[[resources]]` entry for published or private buffers and textures."),
    ("piece_derive", "Derive Table Keys", "Keys of the `[derive]` compute table that runs in the producer on `caliper.step()`."),
    ("piece_draw", "Draw Table Keys", "Keys of the `[draw]` table that runs each viewer frame on Metal, Vulkan, or WebGPU."),
    ("piece_draw_pass", "Draw Pass Keys", "Keys of each `[[draw.passes]]` compute or render pass entry."),
    ("piece_ui", "UI Table Keys", "Keys of the `[ui]` table that runs a sandboxed Luau script in a `ui` panel every frame."),
]


def enum_fields(path: str, schema: dict):
    """Visit fields of nested objects and array items in a manifest definition."""
    if "enum" in schema:
        yield path, frozenset(schema["enum"])
    for name, field in schema.get("properties", {}).items():
        yield from enum_fields(f"{path}.{name}", field)
    if "items" in schema:
        yield from enum_fields(f"{path}[]", schema["items"])


def check_enums(defs: dict, enums: list[tuple[str, list[str]]]) -> list[str]:
    # The three schema lists declare the strings for Layout.element. In C++,
    # element_layout in piece_checks.cpp checks plain_type and narrow_per_word.
    # The array kTextureFormats in piece.h declares the strings for Resource.format.
    string_fields = {
        "piece_input.element", "piece_resource.element", "piece_draw.buffers[].element",
        "piece_resource.format",
    }
    # Match each field once. The schema and the header can list values in different orders.
    fields: dict[frozenset[str], list[str]] = {}
    for name, definition in defs.items():
        if not (name.startswith("piece_") or name in ("piece", "program_instance")):
            continue
        for field, values in enum_fields(name, definition):
            if name == "program_instance" and field != "program_instance.piece.from":
                continue
            if field not in string_fields:
                fields.setdefault(values, []).append(field)

    problems = []
    if not fields:
        problems.append(f"{SCHEMA_REL}: no manifest enum fields for {PIECE_H_REL}")
    for name, members in enums:
        matches = fields.get(frozenset(members))
        if matches:
            matches.pop()
        else:
            problems.append(f"{PIECE_H_REL}: no field in {SCHEMA_REL} matches {name} {members}")
    for values, names in fields.items():
        for field in names:
            problems.append(f"{SCHEMA_REL}: no enumeration in {PIECE_H_REL} matches {field} {sorted(values)}")
    return problems


def load_and_check(root: pathlib.Path) -> tuple[dict, list[str]]:
    problems: list[str] = []
    for rel in (PIECE_H_REL, PIECES_H_REL, CHECKS_CPP_REL, LIMITS_REL, SCHEMA_REL):
        if not (root / rel).is_file():
            problems.append("%s: file does not exist" % rel)
    if problems:
        return {}, problems

    piece_h = (root / PIECE_H_REL).read_text(encoding="utf-8")
    pieces_h = (root / PIECES_H_REL).read_text(encoding="utf-8")
    checks_cpp = (root / CHECKS_CPP_REL).read_text(encoding="utf-8")
    schema = json.loads((root / SCHEMA_REL).read_text(encoding="utf-8"))

    codes_map: dict[str, str] = {}
    codes_h_path = root / CODES_H_REL
    if codes_h_path.is_file():
        codes_map = parse_codes_gen_h(codes_h_path.read_text(encoding="utf-8"))

    defs = schema.get("$defs") or {}
    header = strip_comments(piece_h)
    native = native_enums(header)
    problems.extend(check_enums(defs, native))
    try:
        values, selected = piece_limits(root, header, defs)
        limits = limit_rows(piece_h, values)
        arrays, enums = manifest_types(header, defs, [name for name, _ in native])
    except KeyError as exc:
        return {}, [*problems, f"{OUTPUT_REL}: missing piece declaration {exc}"]
    except ValueError as exc:
        return {}, [*problems, f"{OUTPUT_REL}: invalid piece declaration: {exc}"]
    try:
        codes, bindings = parse_pieces_h(pieces_h, codes_map=codes_map, selected=selected)
    except ValueError as exc:
        problems.append("%s: %s" % (PIECES_H_REL, exc))
        return {}, problems
    if not codes:
        problems.append("%s: no check/error codes parsed" % PIECES_H_REL)

    known_code_consts = {cname for cname, _, _ in codes}
    used_in_checks = set(FAIL_CALL_RE.findall(checks_cpp))
    unknown_consts = sorted(used_in_checks - known_code_consts)
    if unknown_consts:
        problems.append(
            "%s: fail() uses code constants missing from %s: %s"
            % (CHECKS_CPP_REL, PIECES_H_REL, ", ".join(unknown_consts))
        )

    for def_key, _, _ in SCHEMA_SECTIONS:
        if def_key not in defs:
            problems.append("%s: missing $defs.%s" % (SCHEMA_REL, def_key))

    parsed = {
        "limits": limits,
        "arrays": arrays,
        "enums": enums,
        "codes": codes,
        "bindings": bindings,
        "used_in_checks": used_in_checks,
        "defs": defs,
    }
    return parsed, problems


def render_markdown(parsed: dict) -> str:
    limits = parsed["limits"]
    arrays = parsed["arrays"]
    enums = parsed["enums"]
    codes = parsed["codes"]
    bindings = parsed["bindings"]
    used_in_checks = parsed["used_in_checks"]
    defs = parsed["defs"]

    piece_files = ", ".join("`%s`" % f for f in arrays.get("kPieceFiles", []))
    tensor_dtypes = ", ".join("`%s`" % d for d in arrays.get("kTensorDtypes", []))
    tex_formats = ", ".join("`%s`" % f for f in arrays.get("kTextureFormats", []))

    lines = [
        "<!-- Generated by tools/docs/generate_piece_reference.py. Do not edit by hand. -->",
        "",
        "# Piece Format Reference",
        "",
        "A piece defines a portable unit of programmable graphics or interactive UI with `piece.toml` and up to four source files (%s)." % piece_files,
        "Library pieces, workspace pieces, and inline `[[piece]]` entries in a blueprint share one schema, one manifest validator, and one SHA-256 content hash.",
        "The script `tools/docs/generate_piece_reference.py` generates this page from `piece.h`, `pieces.h`, `piece_checks.cpp`, and `caliper-blueprint-v4.schema.json`.",
        "Continuous integration runs `python tools/docs/generate_piece_reference.py --check` and fails when this page drifts from those sources.",
        "[Generated Files and Manual Mirrors](../development/code-conventions.md#generated-files-and-manual-mirrors) gives the commands that regenerate this page.",
        "",
        "## Schema Definitions",
        "",
        "The canonical JSON Schema in `src/core/blueprint/schema/caliper-blueprint-v4.schema.json` validates piece keys, types, patterns, and array bounds.",
        "Tensor inputs accept element types %s, or distinct combinations joined by `|`." % tensor_dtypes,
        "Texture resources accept formats %s." % tex_formats,
        "See [Pieces](../agents/pieces.md) for authoring workflows and [MCP Command Reference](mcp-commands.md#piece-library-commands) for `piece.*` tools.",
        "",
    ]

    for def_key, heading, intro in SCHEMA_SECTIONS:
        dobj = defs[def_key]
        req = set(dobj.get("required") or [])
        props = dobj.get("properties") or {}
        lines.extend(
            [
                "### %s" % heading,
                "",
                intro,
                "",
                "| Key | Type | Required | Constraints |",
                "|---|---|---|---|",
            ]
        )
        for pname, pspec in props.items():
            # Show the item type and bounds of a referenced list in its own row.
            if pspec.get("$ref", "").startswith("#/$defs/"):
                target = defs[pspec["$ref"].removeprefix("#/$defs/")]
                if target.get("type") == "array":
                    pspec = target
            req_str = "Yes" if pname in req else "No"
            lines.append(
                "| %s | %s | %s | %s |"
                % (md_code(pname), format_schema_type(pspec), req_str, format_schema_constraints(pspec))
            )
        lines.append("")

    lines.extend(
        [
            "## Manifest Enumerations",
            "",
            "The value types in `src/compute/programs/piece.h` define fixed string enumerations for piece manifests and program pins.",
            "",
            "| Enumeration | Allowed Values |",
            "|---|---|",
        ]
    )
    for ename, vals in enums:
        lines.append("| %s | %s |" % (md_code(ename), ", ".join(md_code(v) for v in vals)))
    lines.append("")

    lines.extend(
        [
            "## Quantitative Limits",
            "",
            "Every limit in `caliper_builder::blueprint::piece_limits` (`src/compute/programs/piece.h`) bounds memory, pass counts, and WebGPU bindings.",
            "The manifest validator in `src/compute/programs/piece_checks.cpp` checks every product in 64-bit arithmetic before buffer allocation.",
            "",
            "| Constant | Limit | Purpose |",
            "|---|---:|---|",
        ]
    )
    for cname, val_str, note in limits:
        lines.append("| %s | %s | %s |" % (md_code(cname), md_code(val_str), md_cell(note or "Piece limit")))
    lines.append("")

    lines.extend(
        [
            "## Composed Module Bindings",
            "",
            "Piece WGSL files never declare `@group` or `@binding` attributes because the composer generates all bindings from `piece.toml`.",
            "The constants in `src/compute/programs/pieces.h` fix the bind group and prelude layout across Metal, Vulkan, and WebGPU.",
            "",
            "| Constant | Value | Binding Role |",
            "|---|---:|---|",
        ]
    )
    for cname, val_str, note in bindings:
        lines.append("| %s | %s | %s |" % (md_code(cname), md_code(val_str), md_cell(note or "Composer constant")))
    lines.append("")

    lines.extend(
        [
            "## Validation and Host Refusal Codes",
            "",
            "The composer, manifest validator (`piece_checks.cpp`), WGSL reflection checker, and host runtimes return structured `piece.*` and `program.*` codes.",
            "",
            "The offscreen quality budget for a UI piece panel is 16 ms or a smaller declared `[ui].frame_ms`.",
            "The settle check uses the component budget for a library panel or control.",
            "",
            "| Code | Constant | Stage | Condition |",
            "|---|---|---|---|",
        ]
    )
    for cname, code_str, note in codes:
        if cname in used_in_checks:
            stage = "Manifest check"
        elif cname in ("kPieceUiLintTextClipped", "kPieceUiLintTextOverlap"):
            stage = "UI offscreen layout check"
        elif cname in {"kPieceUiLintSlowFrame", "kPieceUiLintHeapGrowth"}:
            stage = "UI offscreen quality check"
        elif code_str.startswith("piece.ui_"):
            stage = "UI static check"
        elif (
            code_str.startswith("program.resources_")
            or code_str.startswith("program.resource_")
            or code_str.startswith("program.draw_")
            or code_str.startswith("program.ui_")
            or cname == "kProgramBrowserRefused"
        ):
            stage = "Host runtime"
        else:
            stage = "Composer and reflection"
        lines.append("| %s | %s | %s | %s |" % (md_code(code_str), md_code(cname), stage, md_cell(note)))
    lines.append("")

    return "\n".join(lines)


def script_types(text: str) -> str:
    """Name each parameter type as a script declares it. A script cannot name the read-only view of a type."""
    return re.sub(r"\breadonly<(\w+)>", r"\1", text)


def render_call_card(text: str, colormaps: list[str]) -> str:
    """Read public module fields, including overloads and named furniture types."""
    text = script_types(text)
    records = dict(re.findall(r"^export type (\w+) = \{\n(.*?)^\}", text, re.M | re.S))
    declarations = list(re.finditer(r"^declare (\w+): (?:\{\n(.*?)^\}|(\w+))", text, re.M | re.S))
    if not declarations:
        raise ValueError("no public UI modules parsed")
    titles = {"ui": "Layout and Widgets", "canvas": "Vector Drawing and Gestures",
              "plot": "Plots", "scene": "Scenes", "theme": "Theme Tokens",
              "state": "Shared State", "params": "Parameters", "sources": "Sources",
              "picks": "Linked Picks", "cursor": "Step Cursor", "anim": "Motion",
              "cmd": "Commands", "axis": "Axes", "colorbar": "Colorbar",
              "legend": "Legend", "class_bars": "Class Bars", "tensor_view": "Tensor View",
              "state_typed": "Typed State"}
    lines = ["# Custom Interface Call Card", "",
             "<!-- Generated by tools/docs/generate_piece_reference.py. Do not edit. -->", "",
             "This card lists every public call from `src/runtime/interface_engine/ui_defs.d.luau`.",
             "Optional arguments have `?`. Multiple signatures describe overloads.",
             "Use [Instrument Design](../agents/instrument-design.md) for the five-step method.",
             "[UI Pieces](../development/piece-interfaces.md) defines behavior, option records, and examples.", ""]
    for declaration in declarations:
        module, body, type_name = declaration.groups()
        if type_name:
            if type_name not in records:
                raise ValueError("missing module record: " + type_name)
            body = records[type_name]
        fields = re.findall(r"^    (?:read )?(\w+): (.*?)(?=^    (?:read )?\w+:|\Z)", body, re.M | re.S)
        if not fields:
            raise ValueError("empty module: " + module)
        lines += ["## " + titles.get(module, module.replace("_", " ").title()), "",
                  "| Call or Token | Declaration |", "|---|---|"]
        for name, signature in fields:
            call = f"{module}.{name}" + ("()" if "->" in signature else "")
            lines.append(f"| {md_code(call)} | {md_code(signature.strip().rstrip(','))} |")
        lines.append("")
    lines += ["## Colormap Names", "",
              "These names apply to `theme.colormap()` and image, plot, and scene colormap options.",
              "Names are case-sensitive. Use `greys` for grayscale.", "",
              ", ".join("`" + name + "`" for name in colormaps) + ".", ""]
    return "\n".join(lines)


def run(root: pathlib.Path, write: bool) -> tuple[list[str], str]:
    parsed, problems = load_and_check(root)
    if problems:
        return problems, ""
    rendered = render_markdown(parsed)
    try:
        entries = shared_colors.load_definitions(root)["colormaps"]["entries"]
        card = render_call_card((root / UI_DEFS_REL).read_text(encoding="utf-8"),
                                [entry["name"] for entry in entries])
    except (OSError, ValueError) as exc:
        return ["%s: %s" % (UI_DEFS_REL, exc)], rendered
    for relative, contents in ((OUTPUT_REL, rendered), (CALL_CARD_REL, card)):
        out_path = root / relative
        if write:
            out_path.parent.mkdir(parents=True, exist_ok=True)
            out_path.write_text(contents, encoding="utf-8")
            continue
        actual = out_path.read_text(encoding="utf-8") if out_path.is_file() else ""
        if actual != contents:
            diff = difflib.unified_diff(actual.splitlines(), contents.splitlines(), "page", "declarations", lineterm="", n=0)
            problems.append(f"{relative}: out of date (run tools/docs/generate_piece_reference.py --write)\n"
                            + "\n".join(diff))
    return problems, rendered


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--root",
        type=pathlib.Path,
        default=pathlib.Path(__file__).resolve().parents[2],
        help="repository root (default: parent of tools/)",
    )
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true", help="verify both pages and bundled WGSL layouts")
    mode.add_argument("--write", action="store_true", help="write both pages and bundled WGSL layouts")
    args = parser.parse_args(argv)

    root = args.root.resolve()
    problems, _ = run(root, write=args.write)
    problems.extend(piece_layouts.generate(root, write=args.write))
    if problems:
        for p in problems:
            print(p)
        print("%d problem(s) in piece format reference" % len(problems))
        return 1
    if args.write:
        print("Wrote %s, %s and bundled WGSL layouts" % (OUTPUT_REL, CALL_CARD_REL))
    else:
        print("Piece reference, UI call card and bundled WGSL layouts complete and up to date")
    return 0


if __name__ == "__main__":
    sys.exit(main())

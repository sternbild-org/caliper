#!/usr/bin/env python3
"""Generate and validate docs/reference/wire-protocol-3-2.md against its sources.

Reads:
  - sdk/c/include/caliper/live_net.h
  - registry/limits.toml
  - src/compute/programs/library/pieces/*/1/piece.toml
  - tools/colors/shared_colors.json
  - sdk/python/caliper/_wire_programs.py
  - tests/support/fixtures/wire_v3/v3_2/scene_update_mesh.bin
  - tests/support/fixtures/wire_v3/v3_2/

In --check mode (the default), verifies the generated mesh example block between
HTML comment markers and validates bound tables and constants across the page.
In --write mode, updates the generated mesh example block when all bound checks
pass.

Exit codes:
  0  Check passed or file written cleanly.
  1  Generated block drift or bound-check mismatch.
  2  Invalid root, missing source, malformed markers, or bad CLI flags.

Usage:
  generate_wire_3_2_reference.py [--root <repo_root>] [--check | --write]
"""

from __future__ import annotations

import argparse
import ast
import json
import math
import pathlib
import re
import struct
import sys
import tomllib

DOC_REL = "docs/reference/wire-protocol-3-2.md"
LIVE_NET_H_REL = "sdk/c/include/caliper/live_net.h"
LIMITS_TOML_REL = "registry/limits.toml"
SHARED_COLORS_REL = "tools/colors/shared_colors.json"
WIRE_PROGRAMS_PY_REL = "sdk/python/caliper/_wire_programs.py"
PIECES_DIR_REL = "src/compute/programs/library/pieces"
FIXTURES_DIR_REL = "tests/support/fixtures/wire_v3/v3_2"
MESH_BIN_REL = "tests/support/fixtures/wire_v3/v3_2/scene_update_mesh.bin"

BEGIN_MARKER = "<!-- BEGIN generated wire 3.2 mesh example -->"
END_MARKER = "<!-- END generated wire 3.2 mesh example -->"

# Capabilities defined before protocol 3.2 in live_net.h.
PRE_3_2_CAPS: frozenset[str] = frozenset(
    {
        "CALIPER_NET_CAP_EVENTS",
        "CALIPER_NET_CAP_ARROW_IPC",
        "CALIPER_NET_CAP_CONTROLS",
        "CALIPER_NET_CAP_SELECTION",
    }
)

# Scene library pieces documented in the Piece Form layout table.
SCENE_LIBRARY_PIECES: tuple[tuple[str, int], ...] = (
    ("points", 1),
    ("lines", 1),
    ("arrows", 1),
    ("boxes", 1),
    ("mesh", 1),
    ("depth", 1),
    ("segmentation", 1),
    ("image", 1),
)

# Little-endian struct formats and byte widths for wire section dtypes.
DTYPE_STRUCT: dict[str, tuple[str, int]] = {
    "f32": ("<f", 4),
    "f16": ("<e", 2),
    "bf16": ("<H", 2),
    "i64": ("<q", 8),
    "i32": ("<i", 4),
    "u8": ("<B", 1),
    "u16": ("<H", 2),
}

# Texel byte widths for published texture formats in piece.toml.
TEXTURE_TEXEL_BYTES: dict[str, int] = {
    "rgba8unorm": 4,
    "r32uint": 4,
    "r8unorm": 1,
}

# WGSL scalar storage sizes and alignments in bytes.
WGSL_SCALAR_LAYOUT: dict[str, tuple[int, int]] = {
    "f32": (4, 4),
    "i32": (4, 4),
    "u32": (4, 4),
    "f16": (2, 2),
    "u16": (2, 2),
    "u8": (1, 1),
}

# Hex dump prints 16 bytes per row to match wire-protocol-3-2.md.
HEX_DUMP_ROW_BYTES = 16

FENCE_RE = re.compile(r"^\s{0,3}(`{3,}|~{3,})")
HEADING_RE = re.compile(r"^\s{0,3}(#{1,6})[ \t]+(.*?)(?:[ \t]+#+)?[ \t]*$")
TABLE_SEP_RE = re.compile(r"^\|\s*:?-{3,}:?\s*(\|\s*:?-{3,}:?\s*)+\|?$")
DEFINE_RE = re.compile(r"^\s*#define\s+([A-Z][A-Z0-9_]*)\s+(.+)$")
C_INT_SUFFIX_RE = re.compile(r"\b(0[xX][0-9A-Fa-f]+|\d+)[uUlL]+\b")
INLINE_CODE_RE = re.compile(r"(?<!`)`([^`\n]+)`(?!`)")
STEM_TOKEN_RE = re.compile(r"^[a-z][a-z0-9]*_[a-z0-9_]+$")
BIN_REF_RE = re.compile(r"^v3_2/([a-z0-9_]+)\.bin$")
LIMITS_COPY_RE = re.compile(r"#define\s+(CALIPER_NET_[A-Z0-9_]+)")


class InputError(Exception):
    """Raised on invalid root, missing source, or malformed input files."""


class HeaderData:
    """Parsed constants and tables from sdk/c/include/caliper/live_net.h."""

    def __init__(self) -> None:
        self.num_macros: dict[str, int | float] = {}
        self.string_macros: dict[str, str] = {}
        self.all_msg_types: dict[int, str] = {}
        self.v3_2_msg_types: dict[str, int] = {}
        self.all_dtypes: dict[int, str] = {}
        self.dtype_sizes: dict[int, int] = {}
        self.v3_2_kinds: dict[str, int] = {}
        self.v3_2_error_codes: dict[str, str] = {}
        self.all_caps: dict[str, str] = {}
        self.v3_2_caps: dict[str, str] = {}


def _eval_ast_num(node: ast.AST, env: dict[str, int | float]) -> int | float:
    if isinstance(node, ast.Expression):
        return _eval_ast_num(node.body, env)
    if isinstance(node, ast.Constant) and isinstance(node.value, (int, float)) and not isinstance(node.value, bool):
        return node.value
    if isinstance(node, ast.Name) and node.id in env:
        return env[node.id]
    if isinstance(node, ast.UnaryOp):
        val = _eval_ast_num(node.operand, env)
        if isinstance(node.op, ast.UAdd):
            return +val
        if isinstance(node.op, ast.USub):
            return -val
    if isinstance(node, ast.BinOp):
        left = _eval_ast_num(node.left, env)
        right = _eval_ast_num(node.right, env)
        if isinstance(node.op, ast.Add):
            return left + right
        if isinstance(node.op, ast.Sub):
            return left - right
        if isinstance(node.op, ast.Mult):
            return left * right
        if isinstance(node.op, ast.LShift) and isinstance(left, int) and isinstance(right, int):
            return left << right
    raise ValueError("unsupported C numeric expression")


def _eval_c_numeric_expr(rhs: str, env: dict[str, int | float]) -> int | float | None:
    cleaned = C_INT_SUFFIX_RE.sub(r"\1", rhs.strip())
    if not cleaned:
        return None
    try:
        tree = ast.parse(cleaned, mode="eval")
        return _eval_ast_num(tree, env)
    except (SyntaxError, ValueError, TypeError):
        return None


def parse_live_net_h(text: str) -> HeaderData:
    """Parse protocol 3.2 macros, enums, and dtype sizes from live_net.h."""
    data = HeaderData()
    enum_kind: str | None = None
    in_3_2_block = False

    for line in text.splitlines():
        if "typedef enum CaliperNetMessageType" in line:
            enum_kind = "msg"
            continue
        if "typedef enum CaliperNetDType" in line:
            enum_kind = "dtype"
            continue
        if enum_kind is not None:
            if "}" in line:
                enum_kind = None
                continue
            code = re.sub(r"/\*.*?\*/", "", line)
            code = re.sub(r"//.*$", "", code)
            if enum_kind == "msg":
                m_msg = re.search(r"\b(CALIPER_NET_MSG_([A-Z0-9_]+))\s*=\s*(0[xX][0-9A-Fa-f]+|\d+)", code)
                if m_msg:
                    val = int(m_msg.group(3), 0)
                    data.num_macros[m_msg.group(1)] = val
                    data.all_msg_types[val] = m_msg.group(2).lower()
            elif enum_kind == "dtype":
                m_dt = re.search(r"\b(CALIPER_NET_DTYPE_([A-Z0-9_]+))\s*=\s*(\d+)", code)
                if m_dt:
                    val = int(m_dt.group(3), 10)
                    data.num_macros[m_dt.group(1)] = val
                    data.all_dtypes[val] = m_dt.group(2).lower()
            continue

        m_def = DEFINE_RE.match(line)
        if not m_def:
            continue
        macro = m_def.group(1)
        rhs = re.sub(r"/\*.*?\*/", "", m_def.group(2))
        rhs = re.sub(r"//.*$", "", rhs).strip()
        if macro == "CALIPER_NET_MINOR_3_2":
            in_3_2_block = True

        m_str = re.fullmatch(r'"([^"]*)"', rhs)
        if m_str:
            str_val = m_str.group(1)
            data.string_macros[macro] = str_val
            if macro.startswith("CALIPER_NET_CAP_"):
                data.all_caps[macro] = str_val
                if macro not in PRE_3_2_CAPS:
                    data.v3_2_caps[macro] = str_val
            if in_3_2_block and macro.startswith("CALIPER_NET_ERR_"):
                data.v3_2_error_codes[macro] = str_val
            continue

        if rhs in data.string_macros:
            data.string_macros[macro] = data.string_macros[rhs]
            continue

        num_val = _eval_c_numeric_expr(rhs, data.num_macros)
        if num_val is not None:
            data.num_macros[macro] = num_val
            if isinstance(num_val, int):
                if macro.startswith("CALIPER_NET_MSG_"):
                    msg_name = macro[len("CALIPER_NET_MSG_") :].lower()
                    data.all_msg_types[num_val] = msg_name
                    data.v3_2_msg_types[msg_name] = num_val
                elif macro.startswith("CALIPER_NET_KIND_"):
                    kind_name = macro[len("CALIPER_NET_KIND_") :].lower()
                    data.v3_2_kinds[kind_name] = num_val
                elif macro.startswith("CALIPER_NET_DTYPE_"):
                    dtype_name = macro[len("CALIPER_NET_DTYPE_") :].lower()
                    data.all_dtypes[num_val] = dtype_name

    m_fn = re.search(r"caliper_net_dtype_size\s*\([^)]*\)\s*\{(.*?)\n\}", text, re.S)
    if m_fn:
        for m_case in re.finditer(r"case\s+([A-Za-z0-9_]+)\s*:\s*return\s+(\d+)u?\s*;", m_fn.group(1)):
            label = m_case.group(1)
            size = int(m_case.group(2), 10)
            if label.isdigit():
                dtype_id = int(label, 10)
            elif label in data.num_macros and isinstance(data.num_macros[label], int):
                dtype_id = data.num_macros[label]
            else:
                continue
            data.dtype_sizes[dtype_id] = size

    return data


def _load_limits_toml(path: pathlib.Path) -> dict[str, int | float]:
    try:
        raw = tomllib.loads(path.read_text(encoding="utf-8"))
    except (OSError, tomllib.TOMLDecodeError) as exc:
        raise InputError(f"{LIMITS_TOML_REL}: {exc}") from exc
    limits = raw.get("limit")
    if not isinstance(limits, dict):
        raise InputError(f"{LIMITS_TOML_REL}: missing [limit] table")

    mapping: dict[str, int | float] = {}
    for entry in limits.values():
        if not isinstance(entry, dict) or entry.get("status") != "active":
            continue
        value = entry.get("value")
        if not isinstance(value, (int, float)) or isinstance(value, bool):
            continue
        copies = entry.get("copies")
        if not isinstance(copies, list):
            continue
        for copy in copies:
            if not isinstance(copy, dict) or copy.get("file") != LIVE_NET_H_REL:
                continue
            pattern = copy.get("pattern", "")
            if not isinstance(pattern, str):
                continue
            m = LIMITS_COPY_RE.search(pattern)
            if m:
                mapping[m.group(1)] = value
    return mapping


def _round_up(align: int, value: int) -> int:
    return ((value + align - 1) // align) * align


def _wgsl_type_layout(type_expr: str) -> tuple[int, int]:
    cleaned = type_expr.strip()
    if cleaned in WGSL_SCALAR_LAYOUT:
        return WGSL_SCALAR_LAYOUT[cleaned]
    m_vec = re.fullmatch(r"vec([234])<([a-z0-9]+)>", cleaned)
    if m_vec:
        count = int(m_vec.group(1), 10)
        elem_size, _ = _wgsl_type_layout(m_vec.group(2))
        align = elem_size * (4 if count == 3 else count)
        return elem_size * count, align
    m_mat = re.fullmatch(r"mat([234])x([234])<([a-z0-9]+)>", cleaned)
    if m_mat:
        cols = int(m_mat.group(1), 10)
        rows = int(m_mat.group(2), 10)
        col_size, col_align = _wgsl_type_layout(f"vec{rows}<{m_mat.group(3)}>")
        col_stride = _round_up(col_align, col_size)
        return cols * col_stride, col_align
    m_arr = re.fullmatch(r"array<([^,>]+),\s*(\d+)>", cleaned)
    if m_arr:
        elem_size, elem_align = _wgsl_type_layout(m_arr.group(1))
        count = int(m_arr.group(2), 10)
        return _round_up(elem_align, elem_size) * count, elem_align
    raise InputError(f"unsupported WGSL type in piece.toml: {type_expr!r}")


def _resource_element_bytes(res: dict) -> int:
    kind = res.get("kind")
    if kind == "texture":
        fmt = res.get("format", "rgba8unorm")
        if fmt not in TEXTURE_TEXEL_BYTES:
            raise InputError(f"unsupported texture format in piece.toml: {fmt!r}")
        return TEXTURE_TEXEL_BYTES[fmt]
    if kind == "buffer":
        if "element" in res:
            size, align = _wgsl_type_layout(str(res["element"]))
            return _round_up(align, size)
        fields = res.get("fields")
        if not isinstance(fields, list) or not fields:
            raise InputError(f"buffer resource {res.get('id')!r} has neither element nor fields")
        offset = 0
        max_align = 1
        for field_decl in fields:
            if ":" not in str(field_decl):
                raise InputError(f"malformed WGSL field declaration: {field_decl!r}")
            _, _, type_expr = str(field_decl).partition(":")
            fsize, falign = _wgsl_type_layout(type_expr)
            offset = _round_up(falign, offset) + fsize
            max_align = max(max_align, falign)
        return _round_up(max_align, offset)
    raise InputError(f"unsupported resource kind in piece.toml: {kind!r}")


def _load_piece_layouts(root: pathlib.Path) -> dict[str, list[tuple[str, int]]]:
    pieces_dir = root / PIECES_DIR_REL
    if not pieces_dir.is_dir():
        raise InputError(f"{PIECES_DIR_REL}: directory does not exist")
    layouts: dict[str, list[tuple[str, int]]] = {}
    for name, version in SCENE_LIBRARY_PIECES:
        toml_path = pieces_dir / name / str(version) / "piece.toml"
        if not toml_path.is_file():
            raise InputError(f"{toml_path.relative_to(root).as_posix()}: file does not exist")
        try:
            data = tomllib.loads(toml_path.read_text(encoding="utf-8"))
        except (OSError, tomllib.TOMLDecodeError) as exc:
            raise InputError(f"{toml_path.relative_to(root).as_posix()}: {exc}") from exc
        published: list[tuple[str, int]] = []
        for res in data.get("resources", []):
            if not isinstance(res, dict) or res.get("publish", True) is False:
                continue
            res_id = res.get("id")
            if not isinstance(res_id, str) or not res_id:
                raise InputError(f"{toml_path.relative_to(root).as_posix()}: resource missing id")
            published.append((res_id, _resource_element_bytes(res)))
        layouts[f"{name}@{version}"] = published
    return layouts


def _load_wire_colormaps(path: pathlib.Path) -> list[tuple[int, str]]:
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise InputError(f"{SHARED_COLORS_REL}: {exc}") from exc
    entries = data.get("colormaps", {}).get("entries")
    if not isinstance(entries, list):
        raise InputError(f"{SHARED_COLORS_REL}: missing colormaps.entries list")
    wire_entries = [
        (int(entry["id"]), str(entry["name"]))
        for entry in entries
        if isinstance(entry, dict) and entry.get("live_wire_v3") is True
    ]
    wire_entries.sort(key=lambda pair: pair[0])
    if [idx for idx, _ in wire_entries] != list(range(len(wire_entries))):
        raise InputError(f"{SHARED_COLORS_REL}: live_wire_v3 colormap ids are not contiguous from 0")
    return wire_entries


def _extract_meta_keys(
    func_node: ast.FunctionDef, str_consts: dict[str, str]
) -> tuple[set[str], set[str]]:
    keys: set[str] = set()
    ops: set[str] = set()
    for node in ast.walk(func_node):
        if not isinstance(node, ast.Call) or len(node.args) < 2:
            continue
        is_getter = False
        if isinstance(node.func, ast.Name) and node.func.id in {"_req", "_opt"}:
            is_getter = True
        elif (
            isinstance(node.func, ast.IfExp)
            and isinstance(node.func.body, ast.Name)
            and node.func.body.id in {"_req", "_opt"}
            and isinstance(node.func.orelse, ast.Name)
            and node.func.orelse.id in {"_req", "_opt"}
        ):
            is_getter = True
        if not is_getter:
            continue
        key_arg = node.args[1]
        if not (isinstance(key_arg, ast.Constant) and isinstance(key_arg.value, str)):
            continue
        key = key_arg.value
        keys.add(key)
        if key == "op" and len(node.args) >= 3 and isinstance(node.args[2], ast.Lambda):
            body = node.args[2].body
            if (
                isinstance(body, ast.Compare)
                and len(body.ops) == 1
                and isinstance(body.ops[0], ast.In)
                and isinstance(body.comparators[0], (ast.Tuple, ast.List, ast.Set))
            ):
                for elt in body.comparators[0].elts:
                    if isinstance(elt, ast.Constant) and isinstance(elt.value, str):
                        ops.add(elt.value)
                    elif isinstance(elt, ast.Name) and elt.id in str_consts:
                        ops.add(str_consts[elt.id])
    return keys, ops


def _parse_wire_programs_py(path: pathlib.Path) -> tuple[set[str], set[str], set[str]]:
    try:
        tree = ast.parse(path.read_text(encoding="utf-8"))
    except (OSError, SyntaxError) as exc:
        raise InputError(f"{WIRE_PROGRAMS_PY_REL}: {exc}") from exc

    str_consts: dict[str, str] = {}
    program_from_frame: ast.FunctionDef | None = None
    instance_fn: ast.FunctionDef | None = None

    for node in tree.body:
        if isinstance(node, ast.Assign) and len(node.targets) == 1:
            target = node.targets[0]
            if isinstance(target, ast.Name) and isinstance(node.value, ast.Constant) and isinstance(node.value.value, str):
                str_consts[target.id] = node.value.value
            elif (
                isinstance(target, ast.Tuple)
                and isinstance(node.value, ast.Tuple)
                and len(target.elts) == len(node.value.elts)
            ):
                for tgt, val in zip(target.elts, node.value.elts):
                    if isinstance(tgt, ast.Name) and isinstance(val, ast.Constant) and isinstance(val.value, str):
                        str_consts[tgt.id] = val.value
        elif isinstance(node, ast.ClassDef) and node.name == "Program":
            for item in node.body:
                if isinstance(item, ast.FunctionDef) and item.name == "from_frame":
                    program_from_frame = item
        elif isinstance(node, ast.FunctionDef) and node.name == "_program_instance":
            instance_fn = node

    if program_from_frame is None:
        raise InputError(f"{WIRE_PROGRAMS_PY_REL}: Program.from_frame not found")
    if instance_fn is None:
        raise InputError(f"{WIRE_PROGRAMS_PY_REL}: _program_instance not found")

    program_keys, program_ops = _extract_meta_keys(program_from_frame, str_consts)
    instance_keys, _ = _extract_meta_keys(instance_fn, str_consts)
    return program_keys, program_ops, instance_keys


def _fmt_bytes(blob: bytes) -> str:
    return " ".join(f"{b:02x}" for b in blob)


def _fmt_number(value: int | float) -> str:
    if isinstance(value, int):
        return f"\u2212{-value}" if value < 0 else str(value)
    if math.isfinite(value) and value == int(value):
        whole = int(value)
        return f"\u2212{-whole}" if whole < 0 else str(whole)
    text = f"{value:.7g}"
    return "\u2212" + text[1:] if text.startswith("-") else text


def _fmt_shape(shape: list[int]) -> str:
    if len(shape) == 1:
        return f"({shape[0]},)"
    return "(" + ", ".join(str(dim) for dim in shape) + ")"


def _fmt_section_values(sec_bytes: bytes, dtype_name: str, shape: list[int]) -> str:
    if dtype_name not in DTYPE_STRUCT:
        raise InputError(f"unsupported section dtype in fixture: {dtype_name!r}")
    fmt_char, item_size = DTYPE_STRUCT[dtype_name]
    count = 1
    for dim in shape:
        count *= dim
    if len(sec_bytes) != count * item_size:
        raise InputError(f"section byte length {len(sec_bytes)} does not match shape {shape} ({dtype_name})")
    values = [struct.unpack_from(fmt_char, sec_bytes, i * item_size)[0] for i in range(count)]
    if len(shape) == 1:
        return ", ".join(_fmt_number(v) for v in values)
    if len(shape) == 2:
        rows, cols = shape
        parts = []
        for r in range(rows):
            row_vals = ", ".join(_fmt_number(values[r * cols + c]) for c in range(cols))
            parts.append(f"({row_vals})")
        return ", ".join(parts)
    return ", ".join(_fmt_number(v) for v in values)


def render_mesh_example(mesh_bin_path: pathlib.Path, header: HeaderData) -> str:
    """Decode scene_update_mesh.bin and render the hex dump, table, and canonical JSON."""
    raw = mesh_bin_path.read_bytes()
    header_bytes = int(header.num_macros.get("CALIPER_NET_HEADER_BYTES", 24))
    section_align = int(header.num_macros.get("CALIPER_NET_SECTION_ALIGN", 8))
    expected_magic = header.num_macros.get("CALIPER_NET_MAGIC")

    if len(raw) < header_bytes:
        raise InputError(f"{MESH_BIN_REL}: truncated header ({len(raw)} bytes)")
    magic, major, minor, msg_type, _flags, frame_len, meta_len, section_count, _reserved = struct.unpack_from(
        "<IHHHHIIHH", raw, 0
    )
    if expected_magic is not None and magic != expected_magic:
        raise InputError(f"{MESH_BIN_REL}: magic 0x{magic:08x} does not match CALIPER_NET_MAGIC")
    if frame_len != len(raw):
        raise InputError(f"{MESH_BIN_REL}: frame_len {frame_len} does not match file size {len(raw)}")
    meta_offset = header_bytes + 4 * section_count
    meta_end = meta_offset + meta_len
    if meta_end > len(raw):
        raise InputError(f"{MESH_BIN_REL}: metadata extends past frame_len")

    section_lengths = struct.unpack_from(f"<{section_count}I", raw, header_bytes)
    meta_bytes = raw[meta_offset:meta_end]
    try:
        meta = json.loads(meta_bytes.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError) as exc:
        raise InputError(f"{MESH_BIN_REL}: invalid UTF-8 JSON metadata: {exc}") from exc
    if not isinstance(meta, dict):
        raise InputError(f"{MESH_BIN_REL}: metadata is not a JSON object")

    sections_meta = meta.get("sections", [])
    if not isinstance(sections_meta, list) or len(sections_meta) != section_count:
        raise InputError(f"{MESH_BIN_REL}: metadata sections count does not match header section_count")

    msg_name = header.all_msg_types.get(msg_type)
    if msg_name is None:
        raise InputError(f"{MESH_BIN_REL}: unknown message type 0x{msg_type:04x}")

    lines: list[str] = ["```text"]
    for off in range(0, len(raw), HEX_DUMP_ROW_BYTES):
        chunk = raw[off : off + HEX_DUMP_ROW_BYTES]
        lines.append(f"{off:04x}  {_fmt_bytes(chunk)}")
    lines.append("```")
    lines.append("")
    lines.append("| Offset | Bytes | Field | Value |")
    lines.append("|---|---|---|---|")

    magic_text = raw[0:4].decode("ascii")
    lines.append(f"| 0 | `{_fmt_bytes(raw[0:4])}` | `magic` | `{magic_text}` |")
    lines.append(f"| 4 | `{_fmt_bytes(raw[4:6])}`, `{_fmt_bytes(raw[6:8])}` | `major`, `minor` | {major}, {minor} |")
    lines.append(f"| 8 | `{_fmt_bytes(raw[8:10])}` | `type` | `0x{msg_type:04x}`, {msg_name} |")
    lines.append(f"| 12 | `{_fmt_bytes(raw[12:16])}` | `frame_len` | {frame_len} |")
    lines.append(f"| 16 | `{_fmt_bytes(raw[16:20])}` | `meta_len` | {meta_len} |")
    lines.append(f"| 20 | `{_fmt_bytes(raw[20:22])}` | `section_count` | {section_count} |")

    sec_len_bytes = ", ".join(
        f"`{_fmt_bytes(raw[header_bytes + 4 * i : header_bytes + 4 * (i + 1)])}`" for i in range(section_count)
    )
    sec_len_desc = ", ".join(
        f"{length} `{desc['name']}`" for length, desc in zip(section_lengths, sections_meta)
    )
    lines.append(f"| {header_bytes} | {sec_len_bytes} | `section_len` | {sec_len_desc} |")

    first_sec_offset = _round_up(section_align, meta_end)
    meta_pad = first_sec_offset - meta_end if section_count > 0 else 0
    meta_desc = f"{meta_len} bytes, ending at offset {meta_end}"
    if meta_pad > 0:
        meta_desc += f", then {meta_pad} bytes of padding"
    lines.append(
        f"| {meta_offset} | `{_fmt_bytes(meta_bytes[:2])}` to `{_fmt_bytes(meta_bytes[-2:])}` | metadata | {meta_desc} |"
    )

    cursor = meta_end
    for length, desc in zip(section_lengths, sections_meta):
        offset = _round_up(section_align, cursor)
        end = offset + length
        if end > len(raw):
            raise InputError(f"{MESH_BIN_REL}: section {desc.get('name')!r} extends past frame_len")
        sec_bytes = raw[offset:end]
        dtype_id = int(desc["dtype"])
        dtype_name = header.all_dtypes.get(dtype_id)
        if dtype_name is None:
            raise InputError(f"{MESH_BIN_REL}: unknown dtype id {dtype_id}")
        shape = [int(d) for d in desc["shape"]]
        vals_text = _fmt_section_values(sec_bytes, dtype_name, shape)
        lines.append(
            f"| {offset} | `{_fmt_bytes(sec_bytes[:4])}` \u2026 | `{desc['name']}` {dtype_name} {_fmt_shape(shape)} | {vals_text} |"
        )
        cursor = end

    if cursor != frame_len:
        raise InputError(f"{MESH_BIN_REL}: decoded payload ends at {cursor}, expected {frame_len}")

    canonical = json.dumps(meta, sort_keys=True, separators=(",", ":"), ensure_ascii=False)
    lines.append("")
    lines.append("The metadata, in canonical form:")
    lines.append("")
    lines.append("```json")
    lines.append(canonical)
    lines.append("```")
    return "\n".join(lines) + "\n"


def _splice_marked_block(doc_text: str, rendered_body: str) -> str:
    begin_count = doc_text.count(BEGIN_MARKER)
    end_count = doc_text.count(END_MARKER)
    if begin_count != 1 or end_count != 1:
        raise InputError(
            f"{DOC_REL}: expected exactly one begin/end mesh example marker pair "
            f"(found {begin_count} begin, {end_count} end)"
        )
    begin_idx = doc_text.index(BEGIN_MARKER)
    end_idx = doc_text.index(END_MARKER)
    if begin_idx >= end_idx:
        raise InputError(f"{DOC_REL}: end marker precedes begin marker")
    after_begin = begin_idx + len(BEGIN_MARKER)
    if (begin_idx > 0 and doc_text[begin_idx - 1] != "\n") or after_begin >= len(doc_text) or doc_text[after_begin] != "\n":
        raise InputError(f"{DOC_REL}: begin marker must stand on its own line")
    after_end = end_idx + len(END_MARKER)
    if doc_text[end_idx - 1] != "\n" or (after_end < len(doc_text) and doc_text[after_end] != "\n"):
        raise InputError(f"{DOC_REL}: end marker must stand on its own line")
    return doc_text[: after_begin + 1] + rendered_body + doc_text[end_idx:]


def _lines_outside_fences(text: str) -> list[str]:
    out: list[str] = []
    fence: str | None = None
    for line in text.splitlines():
        m = FENCE_RE.match(line)
        if m:
            ch = m.group(1)[0]
            if fence is None:
                fence = ch
            elif line.lstrip().startswith(fence * 3):
                fence = None
            continue
        if fence is None:
            out.append(line)
    return out


def _split_md_row(line: str) -> list[str]:
    stripped = line.strip()
    if stripped.startswith("|"):
        stripped = stripped[1:]
    if stripped.endswith("|"):
        stripped = stripped[:-1]
    return [cell.replace("\\|", "|").strip() for cell in re.split(r"(?<!\\)\|", stripped)]


def _parse_md_tables(text: str) -> list[tuple[str, list[str], list[list[str]]]]:
    lines = _lines_outside_fences(text)
    tables: list[tuple[str, list[str], list[list[str]]]] = []
    current_section = ""
    i = 0
    while i < len(lines):
        line = lines[i]
        hm = HEADING_RE.match(line)
        if hm:
            current_section = hm.group(2).strip()
            i += 1
            continue
        if (
            line.lstrip().startswith("|")
            and i + 1 < len(lines)
            and TABLE_SEP_RE.match(lines[i + 1].strip())
        ):
            headers = _split_md_row(line)
            i += 2
            rows: list[list[str]] = []
            while i < len(lines) and lines[i].lstrip().startswith("|"):
                rows.append(_split_md_row(lines[i]))
                i += 1
            tables.append((current_section, headers, rows))
            continue
        i += 1
    return tables


def _extract_section_lines(text: str, heading: str) -> list[str] | None:
    lines = _lines_outside_fences(text)
    target_level: int | None = None
    collected: list[str] = []
    for line in lines:
        hm = HEADING_RE.match(line)
        if hm:
            level = len(hm.group(1))
            title = hm.group(2).strip()
            if target_level is None:
                if title == heading:
                    target_level = level
            elif level <= target_level:
                break
            else:
                collected.append(line)
        elif target_level is not None:
            collected.append(line)
    return collected if target_level is not None else None


def _parse_doc_number(raw: str) -> int | float | None:
    cleaned = raw.strip().strip("`")
    m_unit = re.fullmatch(r"([0-9][0-9,]*(?:\.[0-9]+)?)\s*(KiB|MiB|GiB)", cleaned)
    if m_unit:
        base = float(m_unit.group(1).replace(",", ""))
        mult = {"KiB": 1024, "MiB": 1024**2, "GiB": 1024**3}[m_unit.group(2)]
        product = base * mult
        return int(product) if product.is_integer() else product
    m_frac = re.fullmatch(r"(\d+)\s*/\s*(\d+)", cleaned)
    if m_frac and int(m_frac.group(2)) != 0:
        return int(m_frac.group(1)) / int(m_frac.group(2))
    if re.fullmatch(r"0[xX][0-9A-Fa-f]+", cleaned):
        return int(cleaned, 16)
    if re.fullmatch(r"-?[0-9][0-9,]*", cleaned):
        return int(cleaned.replace(",", ""), 10)
    if re.fullmatch(r"-?[0-9][0-9,]*\.[0-9]+", cleaned):
        return float(cleaned.replace(",", ""))
    return None


def _numbers_equal(left: int | float, right: int | float) -> bool:
    if isinstance(left, int) and isinstance(right, int):
        return left == right
    return math.isclose(float(left), float(right), rel_tol=0.0, abs_tol=1e-12)


def _check_limits(
    tables: list[tuple[str, list[str], list[list[str]]]],
    header: HeaderData,
    limits_toml: dict[str, int | float],
) -> list[str]:
    problems: list[str] = []
    limit_tables = [(sec, rows) for sec, hdr, rows in tables if hdr == ["Constant", "Value", "Meaning"]]
    if len(limit_tables) != 5:
        problems.append(f"{DOC_REL}: expected 5 limit tables, found {len(limit_tables)}")
        if not limit_tables:
            return problems

    for sec, rows in limit_tables:
        for row in rows:
            if len(row) < 3:
                problems.append(f"{DOC_REL} ({sec}): malformed limit row {row!r}")
                continue
            const_name = row[0].strip().strip("`")
            doc_val = _parse_doc_number(row[1])
            if doc_val is None:
                problems.append(f"{DOC_REL} ({sec}): cannot parse value {row[1]!r} for {const_name}")
                continue
            if const_name not in header.num_macros:
                problems.append(f"{DOC_REL} ({sec}): {const_name} is missing from {LIVE_NET_H_REL}")
            elif not _numbers_equal(doc_val, header.num_macros[const_name]):
                problems.append(
                    f"{DOC_REL} ({sec}): {const_name} is {doc_val}, expected {header.num_macros[const_name]} "
                    f"from {LIVE_NET_H_REL}"
                )
            if const_name in limits_toml and not _numbers_equal(doc_val, limits_toml[const_name]):
                problems.append(
                    f"{DOC_REL} ({sec}): {const_name} is {doc_val}, expected {limits_toml[const_name]} "
                    f"from {LIMITS_TOML_REL}"
                )

            m_extra = re.search(r"`(CALIPER_NET_[A-Z0-9_]+)`(?:,)?\s+is\s+([0-9]+/[0-9]+|[0-9.,]+)", row[2])
            if m_extra:
                extra_name = m_extra.group(1)
                extra_val = _parse_doc_number(m_extra.group(2))
                if extra_val is not None:
                    if extra_name not in header.num_macros:
                        problems.append(f"{DOC_REL} ({sec}): {extra_name} is missing from {LIVE_NET_H_REL}")
                    elif not _numbers_equal(extra_val, header.num_macros[extra_name]):
                        problems.append(
                            f"{DOC_REL} ({sec}): {extra_name} is {extra_val}, expected "
                            f"{header.num_macros[extra_name]} from {LIVE_NET_H_REL}"
                        )
                    if extra_name in limits_toml and not _numbers_equal(extra_val, limits_toml[extra_name]):
                        problems.append(
                            f"{DOC_REL} ({sec}): {extra_name} is {extra_val}, expected "
                            f"{limits_toml[extra_name]} from {LIMITS_TOML_REL}"
                        )
    return problems


def _check_messages_and_constants(
    doc_text: str,
    tables: list[tuple[str, list[str], list[list[str]]]],
    header: HeaderData,
) -> list[str]:
    problems: list[str] = []
    prose = "\n".join(_lines_outside_fences(doc_text))

    # 1. Message Types table (all 12 protocol 3.2 message IDs and names).
    msg_tables = [rows for sec, hdr, rows in tables if sec == "Message Types" and hdr[:2] == ["Id", "Name"]]
    if len(msg_tables) != 1:
        problems.append(f"{DOC_REL}: expected one Message Types table, found {len(msg_tables)}")
    else:
        doc_msgs: dict[str, int] = {}
        for row in msg_tables[0]:
            if len(row) < 2:
                continue
            hex_text = row[0].strip().strip("`")
            msg_name = row[1].strip().strip("`")
            try:
                doc_msgs[msg_name] = int(hex_text, 16)
            except ValueError:
                problems.append(f"{DOC_REL}: invalid message hex id {hex_text!r} for {msg_name!r}")
        for name, expected_id in sorted(header.v3_2_msg_types.items()):
            if name not in doc_msgs:
                problems.append(f"{DOC_REL}: Message Types table omits `{name}` (0x{expected_id:04x})")
            elif doc_msgs[name] != expected_id:
                problems.append(
                    f"{DOC_REL}: message `{name}` has id 0x{doc_msgs[name]:04x}, expected 0x{expected_id:04x}"
                )
        for name in sorted(set(doc_msgs) - set(header.v3_2_msg_types)):
            problems.append(f"{DOC_REL}: Message Types table lists unknown 3.2 message `{name}`")

    # 2. Protocol 3.2 kinds (scene=6, text=7, bars=8, audio=9).
    for kind_name, expected_id in sorted(header.v3_2_kinds.items()):
        matches = [int(m.group(1), 10) for m in re.finditer(rf"`{re.escape(kind_name)}`\s*\((\d+)\)", prose)]
        if not matches:
            problems.append(f"{DOC_REL}: missing kind `{kind_name}` ({expected_id}) declaration")
        for found_id in matches:
            if found_id != expected_id:
                problems.append(f"{DOC_REL}: kind `{kind_name}` has id {found_id}, expected {expected_id}")
        macro = f"CALIPER_NET_KIND_{kind_name.upper()}"
        for m_kind in re.finditer(rf"`(\d+)`\s*\(`{re.escape(macro)}`\)", prose):
            found_id = int(m_kind.group(1), 10)
            if found_id != expected_id:
                problems.append(f"{DOC_REL}: `{macro}` listed as {found_id}, expected {expected_id}")

    # 3. Dtype u16 table (id 6, item size 2).
    dtype_tables = [rows for _, hdr, rows in tables if hdr[:3] == ["Id", "Name", "Item size"]]
    if len(dtype_tables) != 1:
        problems.append(f"{DOC_REL}: expected one Dtype table, found {len(dtype_tables)}")
    else:
        seen_u16 = False
        for row in dtype_tables[0]:
            if len(row) < 3:
                continue
            try:
                dtype_id = int(row[0].strip().strip("`"), 10)
                item_size = int(row[2].strip().strip("`"), 10)
            except ValueError:
                problems.append(f"{DOC_REL}: invalid integer in Dtype row {row!r}")
                continue
            dtype_name = row[1].strip().strip("`")
            if dtype_name == "u16":
                seen_u16 = True
            macro = f"CALIPER_NET_DTYPE_{dtype_name.upper()}"
            expected_id = header.num_macros.get(macro)
            expected_size = header.dtype_sizes.get(dtype_id)
            if expected_id != dtype_id:
                problems.append(f"{DOC_REL}: dtype `{dtype_name}` has id {dtype_id}, expected {expected_id}")
            if expected_size != item_size:
                problems.append(f"{DOC_REL}: dtype `{dtype_name}` has item size {item_size}, expected {expected_size}")
        if not seen_u16:
            problems.append(f"{DOC_REL}: Dtype table omits `u16`")

    # 4. Recording error codes (4 codes in Error Codes and Check Order).
    err_tables = [
        rows for sec, hdr, rows in tables if sec == "Error Codes and Check Order" and hdr == ["Code", "Meaning"]
    ]
    if len(err_tables) != 1:
        problems.append(f"{DOC_REL}: expected one Error Codes table, found {len(err_tables)}")
    else:
        doc_errs = {row[0].strip().strip("`") for row in err_tables[0] if row}
        expected_errs = set(header.v3_2_error_codes.values())
        for code in sorted(expected_errs - doc_errs):
            problems.append(f"{DOC_REL}: Error Codes table omits `{code}`")
        for code in sorted(doc_errs - expected_errs):
            problems.append(f"{DOC_REL}: Error Codes table lists unknown 3.2 error `{code}`")

    # 5. All 3.2 CALIPER_NET_CAP_* capability strings.
    doc_caps: set[str] = set()
    for sec, hdr, rows in tables:
        if sec == "Implementation Status" and hdr == ["Piece", "Built"]:
            for row in rows:
                if len(row) >= 2 and row[0].strip() == "Capability":
                    doc_caps.update(re.findall(r"`([a-z][a-z0-9_]*)`", row[1]))
        elif hdr == ["Capability", "Adds"]:
            for row in rows:
                if row:
                    doc_caps.update(re.findall(r"`([a-z][a-z0-9_]*)`", row[0]))
    expected_caps = set(header.v3_2_caps.values())
    for cap in sorted(expected_caps - doc_caps):
        problems.append(f"{DOC_REL}: protocol 3.2 capability `{cap}` is missing from capability tables")
    for cap in sorted(doc_caps - expected_caps):
        problems.append(f"{DOC_REL}: capability tables list unknown 3.2 capability `{cap}`")

    for m_pair in re.finditer(r"`([a-z][a-z0-9_]*)`\s*\(`(CALIPER_NET_CAP_[A-Z0-9_]+)`\)", prose):
        cap_str, cap_macro = m_pair.group(1), m_pair.group(2)
        if cap_macro not in header.all_caps:
            problems.append(f"{DOC_REL}: capability macro `{cap_macro}` is missing from {LIVE_NET_H_REL}")
        elif header.all_caps[cap_macro] != cap_str:
            problems.append(
                f"{DOC_REL}: `{cap_macro}` documented as `{cap_str}`, expected `{header.all_caps[cap_macro]}`"
            )

    return problems


def _check_piece_layout_table(
    tables: list[tuple[str, list[str], list[list[str]]]],
    piece_layouts: dict[str, list[tuple[str, int]]],
) -> list[str]:
    problems: list[str] = []
    layout_tables = [
        rows for _, hdr, rows in tables if hdr == ["Piece", "Resource", "Element", "Bytes of One Element"]
    ]
    if len(layout_tables) != 1:
        return [f"{DOC_REL}: expected one Piece Form resource layout table, found {len(layout_tables)}"]

    doc_layouts: dict[str, list[tuple[str, int]]] = {}
    for row in layout_tables[0]:
        if len(row) < 4:
            problems.append(f"{DOC_REL}: malformed Piece Form layout row {row!r}")
            continue
        piece_ref = row[0].strip().strip("`")
        res_names = re.findall(r"`([A-Za-z0-9_]+)`", row[1])
        try:
            byte_sizes = [int(tok.strip().replace(",", ""), 10) for tok in row[3].split(",") if tok.strip()]
        except ValueError:
            problems.append(f"{DOC_REL}: invalid element byte list {row[3]!r} for {piece_ref}")
            continue
        if not res_names or len(res_names) != len(byte_sizes):
            problems.append(
                f"{DOC_REL}: resource/byte count mismatch for {piece_ref}: {res_names!r} vs {byte_sizes!r}"
            )
            continue
        doc_layouts.setdefault(piece_ref, []).extend(zip(res_names, byte_sizes))

    for piece_ref, expected in sorted(piece_layouts.items()):
        actual = doc_layouts.get(piece_ref)
        if actual is None:
            problems.append(f"{DOC_REL}: Piece Form table omits `{piece_ref}`")
        elif actual != expected:
            problems.append(
                f"{DOC_REL}: Piece Form layout for `{piece_ref}` is {actual}, expected {expected} from piece.toml"
            )
    for extra in sorted(set(doc_layouts) - set(piece_layouts)):
        problems.append(f"{DOC_REL}: Piece Form table lists unexpected piece `{extra}`")
    return problems


def _check_wire_colormaps(
    doc_text: str,
    tables: list[tuple[str, list[str], list[list[str]]]],
    header: HeaderData,
    expected_colormaps: list[tuple[int, str]],
) -> list[str]:
    problems: list[str] = []
    for idx, name in expected_colormaps:
        macro = f"CALIPER_NET_COLORMAP_{name.upper()}"
        if header.num_macros.get(macro) != idx:
            problems.append(
                f"{LIVE_NET_H_REL}: `{macro}` is {header.num_macros.get(macro)}, expected {idx} from {SHARED_COLORS_REL}"
            )

    sec_lines = _extract_section_lines(doc_text, "Wire Colormaps")
    if sec_lines is None:
        return [f"{DOC_REL}: missing `## Wire Colormaps` section"]
    section_text = " ".join(line.strip() for line in sec_lines if line.strip())

    count = len(expected_colormaps)
    m_count = re.search(r"supports\s+(\d+)\s+shared colormaps\s*\(`(\d+)`\s+through\s+`(\d+)`\)", section_text)
    if not m_count:
        problems.append(f"{DOC_REL}: Wire Colormaps section missing colormap count summary")
    else:
        found_count, found_lo, found_hi = int(m_count.group(1)), int(m_count.group(2)), int(m_count.group(3))
        if (found_count, found_lo, found_hi) != (count, 0, count - 1):
            problems.append(
                f"{DOC_REL}: Wire Colormaps count ({found_count}, {found_lo}..{found_hi}) "
                f"does not match {SHARED_COLORS_REL} ({count}, 0..{count - 1})"
            )

    doc_colormaps: list[tuple[int, str]] = []
    for m_range in re.finditer(r"Indices\s+`(\d+)`\s+through\s+`(\d+)`\s+are\s+([^.]+)\.", section_text):
        lo = int(m_range.group(1), 10)
        hi = int(m_range.group(2), 10)
        names = re.findall(r"`([a-z0-9_]+)`", m_range.group(3))
        if len(names) != hi - lo + 1:
            problems.append(
                f"{DOC_REL}: Wire Colormaps indices {lo}..{hi} list {len(names)} name(s), expected {hi - lo + 1}"
            )
            continue
        for offset, name in enumerate(names):
            doc_colormaps.append((lo + offset, name))

    doc_colormaps.sort(key=lambda pair: pair[0])
    if doc_colormaps != expected_colormaps:
        problems.append(
            f"{DOC_REL}: Wire Colormaps entries {doc_colormaps} do not match {SHARED_COLORS_REL} {expected_colormaps}"
        )

    for sec, hdr, rows in tables:
        if sec == "Implementation Status" and hdr == ["Piece", "Built"]:
            for row in rows:
                if len(row) >= 2 and row[0].strip() == "Colormaps":
                    m_status = re.search(r"All\s+(\d+)\s+live wire colormaps\s*\(`(\d+)`\s+to\s+`(\d+)`\)", row[1])
                    if not m_status or (
                        int(m_status.group(1)),
                        int(m_status.group(2)),
                        int(m_status.group(3)),
                    ) != (count, 0, count - 1):
                        problems.append(
                            f"{DOC_REL}: Implementation Status Colormaps row does not match {count} (0 to {count - 1})"
                        )
    return problems


def _check_program_keys_and_golden_frames(
    root: pathlib.Path,
    doc_text: str,
    tables: list[tuple[str, list[str], list[list[str]]]],
    program_keys: set[str],
    program_ops: set[str],
    instance_keys: set[str],
) -> list[str]:
    problems: list[str] = []

    prog_tables = [rows for sec, hdr, rows in tables if sec == "`program`" and hdr == ["Key", "Type", "Meaning"]]
    if len(prog_tables) != 1:
        problems.append(f"{DOC_REL}: expected one `program` key table, found {len(prog_tables)}")
    else:
        doc_prog_keys: set[str] = set()
        doc_ops: set[str] = set()
        for row in prog_tables[0]:
            if len(row) < 3:
                continue
            key = row[0].strip().strip("`")
            doc_prog_keys.add(key)
            if key == "op":
                doc_ops.update(re.findall(r"`([a-z0-9_]+)`", row[2]))
        for key in sorted(program_keys - doc_prog_keys):
            problems.append(f"{DOC_REL}: `program` key table omits `{key}` from {WIRE_PROGRAMS_PY_REL}")
        for key in sorted(doc_prog_keys - program_keys):
            problems.append(f"{DOC_REL}: `program` key table lists unknown key `{key}`")
        if doc_ops != program_ops:
            problems.append(
                f"{DOC_REL}: `program` op values {sorted(doc_ops)} do not match {sorted(program_ops)} "
                f"in {WIRE_PROGRAMS_PY_REL}"
            )

    inst_tables = [
        rows
        for sec, hdr, rows in tables
        if sec == "Instance Form of `program`" and hdr == ["Key", "Type", "Meaning"]
    ]
    if len(inst_tables) != 1:
        problems.append(f"{DOC_REL}: expected one Instance Form of `program` key table, found {len(inst_tables)}")
    else:
        doc_inst_keys = {row[0].strip().strip("`") for row in inst_tables[0] if row}
        for key in sorted(instance_keys - doc_inst_keys):
            problems.append(f"{DOC_REL}: Instance Form table omits `{key}` from {WIRE_PROGRAMS_PY_REL}")
        for key in sorted(doc_inst_keys - instance_keys):
            problems.append(f"{DOC_REL}: Instance Form table lists unknown key `{key}`")

    fixtures_dir = root / FIXTURES_DIR_REL
    golden_lines = _extract_section_lines(doc_text, "Golden Frames")
    if golden_lines is None:
        problems.append(f"{DOC_REL}: missing `## Golden Frames` section")
        return problems

    checked_stems = 0
    for line in golden_lines:
        if BEGIN_MARKER in line:
            break
        for m_code in INLINE_CODE_RE.finditer(line):
            token = m_code.group(1).strip()
            m_bin = BIN_REF_RE.fullmatch(token)
            if m_bin:
                stem = m_bin.group(1)
                checked_stems += 1
                if not (fixtures_dir / f"{stem}.bin").is_file() or not (fixtures_dir / f"{stem}.json").is_file():
                    problems.append(f"{DOC_REL}: Golden Frames fixture `{token}` missing under {FIXTURES_DIR_REL}")
            elif STEM_TOKEN_RE.fullmatch(token):
                checked_stems += 1
                if not (fixtures_dir / f"{token}.bin").is_file() or not (fixtures_dir / f"{token}.json").is_file():
                    problems.append(f"{DOC_REL}: Golden Frames stem `{token}` missing under {FIXTURES_DIR_REL}")
            elif "*" in token and "_" in token and "/" not in token and "." not in token:
                checked_stems += 1
                if not any(fixtures_dir.glob(f"{token}.bin")):
                    problems.append(f"{DOC_REL}: Golden Frames pattern `{token}` matches no file in {FIXTURES_DIR_REL}")

    if checked_stems == 0:
        problems.append(f"{DOC_REL}: no golden fixture stems found under `## Golden Frames`")
    return problems


def run(root: pathlib.Path, *, write: bool) -> list[str]:
    """Validate sources and wire-protocol-3-2.md, optionally writing the generated block."""
    if not root.is_dir():
        raise InputError(f"{root}: root directory does not exist")

    required_files = (
        DOC_REL,
        LIVE_NET_H_REL,
        LIMITS_TOML_REL,
        SHARED_COLORS_REL,
        WIRE_PROGRAMS_PY_REL,
        MESH_BIN_REL,
    )
    for rel in required_files:
        if not (root / rel).is_file():
            raise InputError(f"{rel}: required file does not exist under {root}")
    for rel_dir in (PIECES_DIR_REL, FIXTURES_DIR_REL):
        if not (root / rel_dir).is_dir():
            raise InputError(f"{rel_dir}: required directory does not exist under {root}")

    header = parse_live_net_h((root / LIVE_NET_H_REL).read_text(encoding="utf-8"))
    limits_toml = _load_limits_toml(root / LIMITS_TOML_REL)
    piece_layouts = _load_piece_layouts(root)
    wire_colormaps = _load_wire_colormaps(root / SHARED_COLORS_REL)
    program_keys, program_ops, instance_keys = _parse_wire_programs_py(root / WIRE_PROGRAMS_PY_REL)
    rendered_block = render_mesh_example(root / MESH_BIN_REL, header)

    doc_path = root / DOC_REL
    existing_doc = doc_path.read_text(encoding="utf-8")
    updated_doc = _splice_marked_block(existing_doc, rendered_block)

    doc_to_validate = updated_doc if write else existing_doc
    tables = _parse_md_tables(doc_to_validate)

    problems: list[str] = []
    if not write and existing_doc != updated_doc:
        problems.append(
            f"{DOC_REL}: generated mesh example block is out of date "
            "(run python3 tools/docs/generate_wire_3_2_reference.py --write)"
        )
    problems.extend(_check_limits(tables, header, limits_toml))
    problems.extend(_check_messages_and_constants(doc_to_validate, tables, header))
    problems.extend(_check_piece_layout_table(tables, piece_layouts))
    problems.extend(_check_wire_colormaps(doc_to_validate, tables, header, wire_colormaps))
    problems.extend(
        _check_program_keys_and_golden_frames(
            root, doc_to_validate, tables, program_keys, program_ops, instance_keys
        )
    )

    if write and not problems and updated_doc != existing_doc:
        doc_path.write_text(updated_doc, encoding="utf-8", newline="\n")
    return problems


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--root",
        type=pathlib.Path,
        default=pathlib.Path(__file__).resolve().parents[2],
        help="repository root (default: parent of tools/)",
    )
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true", help="verify docs/reference/wire-protocol-3-2.md")
    mode.add_argument("--write", action="store_true", help="update the generated mesh example block")
    args = parser.parse_args(argv)

    try:
        problems = run(args.root.resolve(), write=args.write)
    except InputError as exc:
        print(f"wire-3-2-reference: {exc}", file=sys.stderr)
        return 2

    if problems:
        for problem in problems:
            print(problem, file=sys.stderr)
        print(f"{len(problems)} problem(s) in {DOC_REL}", file=sys.stderr)
        return 1

    if args.write:
        print(f"Updated {DOC_REL}")
    else:
        print(f"{DOC_REL} is complete and up to date")
    return 0


if __name__ == "__main__":
    sys.exit(main())

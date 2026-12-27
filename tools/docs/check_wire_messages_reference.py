#!/usr/bin/env python3
"""Verify the five Caliper Net message reference pages against source declarations.

Reads the C protocol headers, C++ wire structs, Python wire codecs and protocol
validators, registered limits and refusal codes, and shared colormap table, and
compares them against the five message reference pages under docs/reference/:

  - docs/reference/connection-messages.md
  - docs/reference/data-messages.md
  - docs/reference/data-view-messages.md
  - docs/reference/linked-selection-messages.md
  - docs/reference/run-control-messages.md

Usage:
  check_wire_messages_reference.py [--root <repo_root>] [--check]

Exit status:
  0 when all five pages match the authoritative sources.
  1 when any table key, type marker, enum value, capability, or bound drifts.
  2 when the root path, CLI arguments, or required source files are invalid.
"""

from __future__ import annotations

import argparse
import ast
import json
import pathlib
import re
import sys
import tomllib
from dataclasses import dataclass

LIVE_NET_H_REL = "sdk/c/include/caliper/live_net.h"
LIVE_H_REL = "sdk/c/include/caliper/live.h"
WIRE_H_REL = "src/protocol/net/wire.h"
WIRE_FRAME_PY_REL = "sdk/python/caliper/_wire_frame.py"
WIRE_MESSAGES_PY_REL = "sdk/python/caliper/_wire_messages.py"
WIRE_DATAVIEW_PY_REL = "sdk/python/caliper/_wire_dataview.py"
WIRE_CONTROLS_PY_REL = "sdk/python/caliper/_wire_controls.py"
INTERVENTION_PY_REL = "sdk/python/caliper/_intervention_protocol.py"
CONTROLS_TYPES_PY_REL = "sdk/python/caliper/_controls_types.py"
INTERPRET_PY_REL = "sdk/python/caliper/_interpret_protocol.py"
LIMITS_TOML_REL = "registry/limits.toml"
CODES_TOML_REL = "registry/codes.toml"
SHARED_COLORS_REL = "tools/colors/shared_colors.json"

CONNECTION_DOC_REL = "docs/reference/connection-messages.md"
DATA_DOC_REL = "docs/reference/data-messages.md"
DATA_VIEW_DOC_REL = "docs/reference/data-view-messages.md"
SELECTION_DOC_REL = "docs/reference/linked-selection-messages.md"
CONTROL_DOC_REL = "docs/reference/run-control-messages.md"

REQUIRED_FILES = (
    LIVE_NET_H_REL,
    LIVE_H_REL,
    WIRE_H_REL,
    WIRE_FRAME_PY_REL,
    WIRE_MESSAGES_PY_REL,
    WIRE_DATAVIEW_PY_REL,
    WIRE_CONTROLS_PY_REL,
    INTERVENTION_PY_REL,
    CONTROLS_TYPES_PY_REL,
    INTERPRET_PY_REL,
    LIMITS_TOML_REL,
    CODES_TOML_REL,
    SHARED_COLORS_REL,
    CONNECTION_DOC_REL,
    DATA_DOC_REL,
    DATA_VIEW_DOC_REL,
    SELECTION_DOC_REL,
    CONTROL_DOC_REL,
)

_SESSIONS_CLS = "Session" + "s"
_VIEWS_CLS = "View" + "s"

# Extension metadata keys owned by docs/reference/wire-protocol-3-2.md rather than the
# 3.0/3.1 core tables on docs/reference/data-messages.md.
V32_DATA_EXT_KEYS: dict[str, frozenset[str]] = {
    _VIEWS_CLS: frozenset({"timelines"}),
    "Snapshot": frozenset(
        {"labels", "horizontal", "static", "cursor", "empty", "cadence", "sample_rate"}
    ),
    "Series": frozenset({"decimated", "cursor"}),
}

_UNRESOLVED = object()

FENCE_RE = re.compile(r"^\s{0,3}(`{3,}|~{3,})")
HEADING_RE = re.compile(r"^\s{0,3}(#{1,6})[ \t]+(.*?)(?:[ \t]+#+)?[ \t]*$")
TABLE_SEP_RE = re.compile(r"^\|(?:\s*:?-{3,}:?\s*\|)+\s*$")
CELL_SPLIT_RE = re.compile(r"(?<!\\)\|")
BACKTICK_RE = re.compile(r"`([^`\n]+)`")
DEFINE_RE = re.compile(r"^\s*#\s*define\s+([A-Z][A-Z0-9_]*)\s+(.+?)\s*$")
C_STR_RE = re.compile(r'^"([^"]*)"$')
C_INT_RE = re.compile(r"^(0[xX][0-9a-fA-F]+|\d+)[uUlL]*$")
C_SHIFT_RE = re.compile(r"^(\d+)[uUlL]*\s*<<\s*(\d+)[uUlL]*$")
MACRO_COPY_RE = re.compile(r"#define\s+(CALIPER_NET_[A-Z0-9_]+)")


class SourceError(Exception):
    """Raised when the repository root or a required source cannot be loaded."""


@dataclass
class WireStruct:
    name: str
    fields: set[str]
    u32_fields: set[str]


@dataclass
class PyMessageSpec:
    name: str
    meta_keys: set[str]
    req_keys: set[str]
    opt_keys: set[str]
    u32_keys: set[str]


@dataclass
class MdRow:
    line_no: int
    cells: list[str]


@dataclass
class MdTable:
    start_line: int
    headers: list[str]
    rows: list[MdRow]

    def key_map(self) -> dict[str, MdRow]:
        """Map each backticked key in column 0 to its row."""
        mapping: dict[str, MdRow] = {}
        for row in self.rows:
            if not row.cells:
                continue
            tokens = BACKTICK_RE.findall(row.cells[0])
            if tokens:
                for token in tokens:
                    mapping[token] = row
            else:
                mapping[row.cells[0].strip()] = row
        return mapping


@dataclass
class MdSection:
    level: int
    title: str
    line_no: int
    lines: list[tuple[int, str]]
    tables: list[MdTable]

    def full_text(self) -> str:
        return "\n".join(line for _, line in self.lines)


@dataclass
class MdDoc:
    rel: str
    sections: list[MdSection]

    def find(self, title: str) -> MdSection | None:
        for sec in self.sections:
            if sec.title == title:
                return sec
        return None


@dataclass
class Sources:
    c_ints: dict[str, int]
    c_strs: dict[str, str]
    net_kinds: dict[str, int]
    live_snap_flags: dict[str, int]
    wire_structs: dict[str, WireStruct]
    py_frame_consts: dict[str, object]
    py_msg_specs: dict[str, PyMessageSpec]
    py_view_entry_keys: set[str]
    py_dv_consts: dict[str, object]
    py_dv_obj_keys: set[str]
    py_dv_budget_keys: set[str]
    py_dv_axis_keys: set[str]
    py_ctl_consts: dict[str, object]
    py_ctl_specs: dict[str, PyMessageSpec]
    py_details_keys: set[str]
    py_run_keys: set[str]
    py_param_keys: set[str]
    py_action_keys: set[str]
    py_iv_consts: dict[str, object]
    py_ctl_types_consts: dict[str, object]
    py_interp_consts: dict[str, object]
    limits: dict[str, dict[str, object]]
    codes: dict[str, dict[str, object]]
    colors: dict[str, object]


def camel_to_snake(name: str) -> str:
    return re.sub(r"(?<!^)(?=[A-Z])", "_", name).lower()


def strip_c_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def parse_c_int(expr: str, known: dict[str, int]) -> int | None:
    s = expr.strip()
    while s.startswith("(") and s.endswith(")"):
        depth = 0
        wrapped = True
        for idx, ch in enumerate(s):
            if ch == "(":
                depth += 1
            elif ch == ")":
                depth -= 1
                if depth == 0 and idx != len(s) - 1:
                    wrapped = False
                    break
        if not wrapped:
            break
        s = s[1:-1].strip()
    m_int = C_INT_RE.match(s)
    if m_int:
        return int(m_int.group(1), 0)
    m_shift = C_SHIFT_RE.match(s)
    if m_shift:
        return int(m_shift.group(1), 0) << int(m_shift.group(2), 0)
    if s in known:
        return known[s]
    return None


def parse_c_macros(text: str) -> tuple[dict[str, int], dict[str, str]]:
    clean = strip_c_comments(text)
    raw: list[tuple[str, str]] = []
    for line in clean.splitlines():
        m = DEFINE_RE.match(line)
        if m:
            raw.append((m.group(1), m.group(2).strip()))
    ints: dict[str, int] = {}
    strs: dict[str, str] = {}
    for name, expr in raw:
        m_str = C_STR_RE.match(expr)
        if m_str:
            strs[name] = m_str.group(1)
            continue
        val = parse_c_int(expr, ints)
        if val is not None:
            ints[name] = val
    for name, expr in raw:
        if name not in strs and expr in strs:
            strs[name] = strs[expr]
        elif name not in ints and expr in ints:
            ints[name] = ints[expr]
    return ints, strs


def parse_c_enum(text: str, enum_name: str) -> dict[str, int]:
    clean = strip_c_comments(text)
    pattern = re.compile(rf"\btypedef\s+enum\s+{re.escape(enum_name)}\s*\{{([^}}]+)\}}")
    m = pattern.search(clean)
    if not m:
        raise SourceError(f"cannot find enum {enum_name} in {LIVE_NET_H_REL}")
    out: dict[str, int] = {}
    next_val = 0
    for item in m.group(1).split(","):
        entry = item.strip()
        if not entry:
            continue
        if "=" in entry:
            key, rhs = entry.split("=", 1)
            key = key.strip()
            val = parse_c_int(rhs, out)
            if val is None:
                raise SourceError(f"cannot parse enum value for {key} in {enum_name}")
            out[key] = val
            next_val = val + 1
        else:
            out[entry] = next_val
            next_val += 1
    return out


def parse_live_snap_flags(text: str) -> dict[str, int]:
    clean = strip_c_comments(text)
    out: dict[str, int] = {}
    for m in re.finditer(r"\benum(?:\s+[A-Za-z_][A-Za-z0-9_]*)?\s*\{([^}]+)\}", clean):
        for item in m.group(1).split(","):
            entry = item.strip()
            if not entry.startswith("CALIPER_LIVE_SNAP_") or "=" not in entry:
                continue
            key, rhs = entry.split("=", 1)
            val = parse_c_int(rhs, out)
            if val is not None:
                out[key.strip()] = val
    return out


def _split_top_level(text: str, sep: str) -> list[str]:
    parts: list[str] = []
    start = 0
    angles = parens = braces = brackets = 0
    for idx, ch in enumerate(text):
        if ch == "<":
            angles += 1
        elif ch == ">":
            angles = max(0, angles - 1)
        elif ch == "(":
            parens += 1
        elif ch == ")":
            parens = max(0, parens - 1)
        elif ch == "{":
            braces += 1
        elif ch == "}":
            braces = max(0, braces - 1)
        elif ch == "[":
            brackets += 1
        elif ch == "]":
            brackets = max(0, brackets - 1)
        elif ch == sep and angles == 0 and parens == 0 and braces == 0 and brackets == 0:
            parts.append(text[start:idx])
            start = idx + 1
    parts.append(text[start:])
    return parts


def _strip_brace_blocks(body: str) -> str:
    """Remove nested brace blocks while keeping top-level field declarations."""
    out: list[str] = []
    depth = 0
    for ch in body:
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth = max(0, depth - 1)
        elif depth == 0:
            out.append(ch)
    return "".join(out)


def parse_wire_h_structs(text: str) -> dict[str, WireStruct]:
    clean = strip_c_comments(text)
    structs: dict[str, WireStruct] = {}
    pos = 0
    struct_re = re.compile(r"\bstruct\s+([A-Za-z_][A-Za-z0-9_]*)\s*\{")
    while True:
        m = struct_re.search(clean, pos)
        if not m:
            break
        name = m.group(1)
        brace_start = m.end() - 1
        depth = 0
        end = -1
        for idx in range(brace_start, len(clean)):
            ch = clean[idx]
            if ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
                if depth == 0:
                    end = idx
                    break
        if end == -1:
            break
        body = _strip_brace_blocks(clean[brace_start + 1 : end])
        fields: set[str] = set()
        u32_fields: set[str] = set()
        for raw_stmt in body.split(";"):
            stmt = " ".join(raw_stmt.split())
            if not stmt:
                continue
            if stmt.startswith(("static ", "using ", "enum ", "struct ", "public:", "private:")):
                continue
            head_before_eq = stmt.split("=", 1)[0]
            if "(" in head_before_eq:
                continue
            decls = _split_top_level(stmt, ",")
            if not decls:
                continue
            first_lhs = decls[0].split("=", 1)[0].strip()
            m_first = re.search(r"([A-Za-z_][A-Za-z0-9_]*)\s*$", first_lhs)
            if not m_first:
                continue
            type_prefix = first_lhs[: m_first.start()]
            is_u32 = "uint32_t" in type_prefix
            first_name = m_first.group(1)
            fields.add(first_name)
            if is_u32:
                u32_fields.add(first_name)
            for extra in decls[1:]:
                extra_lhs = extra.split("=", 1)[0].strip()
                m_extra = re.search(r"([A-Za-z_][A-Za-z0-9_]*)\s*$", extra_lhs)
                if m_extra:
                    extra_name = m_extra.group(1)
                    fields.add(extra_name)
                    if is_u32:
                        u32_fields.add(extra_name)
        structs[name] = WireStruct(name=name, fields=fields, u32_fields=u32_fields)
        pos = end + 1
    return structs


def _eval_ast(node: ast.AST, env: dict[str, object], seed: dict[str, object]) -> object:
    if isinstance(node, ast.Constant):
        return node.value
    if isinstance(node, ast.Name):
        if node.id in env:
            return env[node.id]
        if node.id in seed:
            return seed[node.id]
        return _UNRESOLVED
    if isinstance(node, ast.Attribute) and isinstance(node.value, ast.Name):
        if node.attr in seed:
            return seed[node.attr]
        return _UNRESOLVED
    if isinstance(node, ast.UnaryOp):
        operand = _eval_ast(node.operand, env, seed)
        if operand is _UNRESOLVED or not isinstance(operand, (int, float)):
            return _UNRESOLVED
        if isinstance(node.op, ast.USub):
            return -operand
        if isinstance(node.op, ast.UAdd):
            return +operand
        return _UNRESOLVED
    if isinstance(node, ast.BinOp):
        left = _eval_ast(node.left, env, seed)
        right = _eval_ast(node.right, env, seed)
        if left is _UNRESOLVED or right is _UNRESOLVED:
            return _UNRESOLVED
        if isinstance(node.op, ast.Add) and isinstance(left, (int, float)) and isinstance(right, (int, float)):
            return left + right
        if isinstance(node.op, ast.Sub) and isinstance(left, (int, float)) and isinstance(right, (int, float)):
            return left - right
        if isinstance(node.op, ast.Mult) and isinstance(left, (int, float)) and isinstance(right, (int, float)):
            return left * right
        if isinstance(node.op, ast.FloorDiv) and isinstance(left, int) and isinstance(right, int) and right != 0:
            return left // right
        if isinstance(node.op, ast.LShift) and isinstance(left, int) and isinstance(right, int):
            return left << right
        if isinstance(node.op, ast.BitOr) and isinstance(left, (set, frozenset)) and isinstance(right, (set, frozenset)):
            return left | right
        return _UNRESOLVED
    if isinstance(node, ast.Tuple):
        vals = [_eval_ast(e, env, seed) for e in node.elts]
        return _UNRESOLVED if any(v is _UNRESOLVED for v in vals) else tuple(vals)
    if isinstance(node, ast.List):
        vals = [_eval_ast(e, env, seed) for e in node.elts]
        return _UNRESOLVED if any(v is _UNRESOLVED for v in vals) else list(vals)
    if isinstance(node, ast.Set):
        vals = [_eval_ast(e, env, seed) for e in node.elts]
        return _UNRESOLVED if any(v is _UNRESOLVED for v in vals) else set(vals)
    if isinstance(node, ast.Dict):
        out: dict[object, object] = {}
        for k_node, v_node in zip(node.keys, node.values):
            if k_node is None:
                return _UNRESOLVED
            k = _eval_ast(k_node, env, seed)
            v = _eval_ast(v_node, env, seed)
            if k is _UNRESOLVED or v is _UNRESOLVED:
                return _UNRESOLVED
            out[k] = v
        return out
    if isinstance(node, ast.Call) and isinstance(node.func, ast.Name):
        if node.func.id == "set" and not node.args and not node.keywords:
            return set()
        if node.func.id == "frozenset" and len(node.args) == 1 and not node.keywords:
            arg = _eval_ast(node.args[0], env, seed)
            if isinstance(arg, (tuple, list, set, frozenset)):
                return frozenset(arg)
    return _UNRESOLVED


def parse_py_constants(tree: ast.Module, seed: dict[str, object] | None = None) -> dict[str, object]:
    env: dict[str, object] = {}
    seed_map = seed or {}
    for node in tree.body:
        if not isinstance(node, ast.Assign) or len(node.targets) != 1:
            continue
        target = node.targets[0]
        val = _eval_ast(node.value, env, seed_map)
        if val is _UNRESOLVED:
            continue
        if isinstance(target, ast.Name):
            env[target.id] = val
        elif (
            isinstance(target, ast.Tuple)
            and isinstance(val, tuple)
            and len(target.elts) == len(val)
            and all(isinstance(el, ast.Name) for el in target.elts)
        ):
            for el, item in zip(target.elts, val):
                if isinstance(el, ast.Name):
                    env[el.id] = item
    return env


def _is_dataclass(node: ast.ClassDef) -> bool:
    for dec in node.decorator_list:
        if isinstance(dec, ast.Name) and dec.id == "dataclass":
            return True
        if isinstance(dec, ast.Call) and isinstance(dec.func, ast.Name) and dec.func.id == "dataclass":
            return True
    return False


def _uses_u32(node: ast.AST) -> bool:
    if isinstance(node, ast.Name) and node.id == "_u32":
        return True
    if isinstance(node, ast.Lambda):
        for sub in ast.walk(node.body):
            if isinstance(sub, ast.Call) and isinstance(sub.func, ast.Name) and sub.func.id == "_u32":
                return True
    return False


def _extract_to_meta_keys(fn: ast.FunctionDef) -> set[str]:
    keys: set[str] = set()
    for stmt in fn.body:
        if isinstance(stmt, ast.Return) and stmt.value is not None:
            val = stmt.value
            if isinstance(val, ast.Call) and val.args:
                val = val.args[0]
            if isinstance(val, ast.Dict):
                for k in val.keys:
                    if isinstance(k, ast.Constant) and isinstance(k.value, str):
                        keys.add(k.value)
        elif isinstance(stmt, ast.Assign) and len(stmt.targets) == 1:
            tgt = stmt.targets[0]
            if isinstance(tgt, ast.Name) and tgt.id == "meta" and isinstance(stmt.value, ast.Dict):
                for k in stmt.value.keys:
                    if isinstance(k, ast.Constant) and isinstance(k.value, str):
                        keys.add(k.value)
    for sub in ast.walk(fn):
        if isinstance(sub, ast.Assign) and len(sub.targets) == 1:
            tgt = sub.targets[0]
            if (
                isinstance(tgt, ast.Subscript)
                and isinstance(tgt.value, ast.Name)
                and tgt.value.id == "meta"
                and isinstance(tgt.slice, ast.Constant)
                and isinstance(tgt.slice.value, str)
            ):
                keys.add(tgt.slice.value)
    return keys


def _extract_from_frame(fn: ast.FunctionDef) -> tuple[set[str], set[str], set[str]]:
    req_keys: set[str] = set()
    opt_keys: set[str] = set()
    u32_keys: set[str] = set()
    for sub in ast.walk(fn):
        if not isinstance(sub, ast.Call) or not isinstance(sub.func, ast.Name):
            continue
        fname = sub.func.id
        if fname not in ("_req", "_opt") or len(sub.args) < 3:
            continue
        key_node = sub.args[1]
        check_node = sub.args[2]
        if not isinstance(key_node, ast.Constant) or not isinstance(key_node.value, str):
            continue
        key = key_node.value
        if fname == "_req":
            req_keys.add(key)
        else:
            opt_keys.add(key)
        if _uses_u32(check_node):
            u32_keys.add(key)
    return req_keys, opt_keys, u32_keys


def parse_py_dataclasses(tree: ast.Module) -> dict[str, PyMessageSpec]:
    specs: dict[str, PyMessageSpec] = {}
    for node in tree.body:
        if not isinstance(node, ast.ClassDef) or not _is_dataclass(node):
            continue
        meta_keys: set[str] = set()
        req_keys: set[str] = set()
        opt_keys: set[str] = set()
        u32_keys: set[str] = set()
        has_to_meta = False
        has_from_frame = False
        for item in node.body:
            if isinstance(item, ast.FunctionDef) and item.name == "to_meta":
                has_to_meta = True
                meta_keys = _extract_to_meta_keys(item)
            elif isinstance(item, ast.FunctionDef) and item.name == "from_frame":
                has_from_frame = True
                req_keys, opt_keys, u32_keys = _extract_from_frame(item)
        if (not has_to_meta or not has_from_frame) and node.bases:
            for base in node.bases:
                if isinstance(base, ast.Name) and base.id in specs:
                    parent = specs[base.id]
                    if not has_to_meta:
                        meta_keys = set(parent.meta_keys)
                    if not has_from_frame:
                        req_keys = set(parent.req_keys)
                        opt_keys = set(parent.opt_keys)
                        u32_keys = set(parent.u32_keys)
                    break
        specs[node.name] = PyMessageSpec(
            name=node.name,
            meta_keys=meta_keys,
            req_keys=req_keys,
            opt_keys=opt_keys,
            u32_keys=u32_keys,
        )
    return specs


def extract_param_dict_keys(tree: ast.Module, func_name: str) -> set[str]:
    for node in tree.body:
        if not isinstance(node, ast.FunctionDef) or node.name != func_name:
            continue
        if not node.args.args:
            return set()
        param = node.args.args[0].arg
        keys: set[str] = set()
        for sub in ast.walk(node):
            if (
                isinstance(sub, ast.Call)
                and isinstance(sub.func, ast.Attribute)
                and sub.func.attr == "get"
                and isinstance(sub.func.value, ast.Name)
                and sub.func.value.id == param
                and sub.args
                and isinstance(sub.args[0], ast.Constant)
                and isinstance(sub.args[0].value, str)
            ):
                keys.add(sub.args[0].value)
            elif (
                isinstance(sub, ast.Subscript)
                and isinstance(sub.value, ast.Name)
                and sub.value.id == param
                and isinstance(sub.slice, ast.Constant)
                and isinstance(sub.slice.value, str)
            ):
                keys.add(sub.slice.value)
            elif isinstance(sub, ast.Compare) and len(sub.comparators) == 1:
                comp = sub.comparators[0]
                if (
                    isinstance(comp, ast.Name)
                    and comp.id == param
                    and isinstance(sub.left, ast.Constant)
                    and isinstance(sub.left.value, str)
                ):
                    keys.add(sub.left.value)
        return keys
    raise SourceError(f"cannot find function {func_name}")


def extract_dataview_keys(tree: ast.Module) -> tuple[set[str], set[str], set[str]]:
    obj_keys: set[str] = set()
    budget_keys: set[str] = set()
    axis_keys: set[str] = set()
    for node in tree.body:
        if not isinstance(node, ast.FunctionDef):
            continue
        if node.name == "_merge":
            for sub in ast.walk(node):
                if isinstance(sub, ast.For) and isinstance(sub.iter, ast.Tuple):
                    for el in sub.iter.elts:
                        if isinstance(el, ast.Constant) and isinstance(el.value, str):
                            obj_keys.add(el.value)
                elif isinstance(sub, ast.Assign) and len(sub.targets) == 1:
                    tgt = sub.targets[0]
                    if (
                        isinstance(tgt, ast.Subscript)
                        and isinstance(tgt.value, ast.Name)
                        and tgt.value.id == "out"
                        and isinstance(tgt.slice, ast.Constant)
                        and isinstance(tgt.slice.value, str)
                    ):
                        obj_keys.add(tgt.slice.value)
        elif node.name == "resolve_data_view":
            for sub in ast.walk(node):
                if isinstance(sub, ast.Call):
                    if (
                        isinstance(sub.func, ast.Attribute)
                        and sub.func.attr == "get"
                        and isinstance(sub.func.value, ast.Name)
                        and sub.func.value.id == "budget"
                        and sub.args
                        and isinstance(sub.args[0], ast.Constant)
                        and isinstance(sub.args[0].value, str)
                    ):
                        budget_keys.add(sub.args[0].value)
                    elif (
                        isinstance(sub.func, ast.Name)
                        and sub.func.id == "_budget_int"
                        and len(sub.args) >= 2
                        and isinstance(sub.args[1], ast.Constant)
                        and isinstance(sub.args[1].value, str)
                    ):
                        budget_keys.add(sub.args[1].value)
        elif node.name == "payload_layout":
            for sub in ast.walk(node):
                if isinstance(sub, ast.Assign) and len(sub.targets) == 1:
                    tgt = sub.targets[0]
                    if (
                        isinstance(tgt, ast.Subscript)
                        and isinstance(tgt.value, ast.Name)
                        and tgt.value.id == "axes"
                        and isinstance(sub.value, ast.Dict)
                    ):
                        for k in sub.value.keys:
                            if isinstance(k, ast.Constant) and isinstance(k.value, str):
                                axis_keys.add(k.value)
                    elif (
                        isinstance(tgt, ast.Subscript)
                        and isinstance(tgt.value, ast.Name)
                        and tgt.value.id in ("a", "t", "r", "c")
                        and isinstance(tgt.slice, ast.Constant)
                        and isinstance(tgt.slice.value, str)
                    ):
                        axis_keys.add(tgt.slice.value)
    return obj_keys, budget_keys, axis_keys


def _split_md_cells(line: str) -> list[str]:
    inner = line.strip()
    if inner.startswith("|"):
        inner = inner[1:]
    if inner.endswith("|"):
        inner = inner[:-1]
    return [cell.strip() for cell in CELL_SPLIT_RE.split(inner)]


def _parse_tables(lines: list[tuple[int, str]]) -> list[MdTable]:
    tables: list[MdTable] = []
    idx = 0
    total = len(lines)
    while idx < total:
        line_no, text = lines[idx]
        if (
            text.lstrip().startswith("|")
            and idx + 1 < total
            and TABLE_SEP_RE.match(lines[idx + 1][1].strip())
        ):
            headers = _split_md_cells(text)
            rows: list[MdRow] = []
            idx += 2
            while idx < total and lines[idx][1].lstrip().startswith("|"):
                r_no, r_text = lines[idx]
                rows.append(MdRow(line_no=r_no, cells=_split_md_cells(r_text)))
                idx += 1
            tables.append(MdTable(start_line=line_no, headers=headers, rows=rows))
            continue
        idx += 1
    return tables


def parse_markdown(rel: str, text: str) -> MdDoc:
    raw_lines = text.splitlines()
    start = 0
    if raw_lines and raw_lines[0].strip() == "---":
        for idx in range(1, len(raw_lines)):
            if raw_lines[idx].strip() in ("---", "..."):
                start = idx + 1
                break
    sections: list[MdSection] = []
    cur_level = 0
    cur_title = ""
    cur_line = 1
    cur_lines: list[tuple[int, str]] = []
    fence: str | None = None

    def flush() -> None:
        if cur_level > 0:
            sections.append(
                MdSection(
                    level=cur_level,
                    title=cur_title,
                    line_no=cur_line,
                    lines=list(cur_lines),
                    tables=_parse_tables(cur_lines),
                )
            )

    for idx in range(start, len(raw_lines)):
        line_no = idx + 1
        line = raw_lines[idx]
        m_fence = FENCE_RE.match(line)
        if m_fence:
            marker = m_fence.group(1)[0]
            if fence is None:
                fence = marker
            elif line.lstrip().startswith(fence * 3):
                fence = None
            continue
        if fence is not None:
            continue
        m_head = HEADING_RE.match(line)
        if m_head:
            flush()
            cur_level = len(m_head.group(1))
            cur_title = m_head.group(2).replace("`", "").strip()
            cur_line = line_no
            cur_lines = []
        else:
            cur_lines.append((line_no, line))
    flush()
    return MdDoc(rel=rel, sections=sections)


def _read_text(root: pathlib.Path, rel: str) -> str:
    path = root / rel
    if not path.is_file():
        raise SourceError(f"missing required file {rel}")
    try:
        return path.read_text(encoding="utf-8")
    except OSError as exc:
        raise SourceError(f"cannot read {rel}: {exc}") from exc


def _parse_py(root: pathlib.Path, rel: str) -> ast.Module:
    try:
        return ast.parse(_read_text(root, rel), filename=rel)
    except SyntaxError as exc:
        raise SourceError(f"cannot parse Python file {rel}: {exc}") from exc


def load_sources(root: pathlib.Path) -> Sources:
    live_net_text = _read_text(root, LIVE_NET_H_REL)
    live_text = _read_text(root, LIVE_H_REL)
    wire_h_text = _read_text(root, WIRE_H_REL)

    c_ints, c_strs = parse_c_macros(live_net_text)
    net_kinds = parse_c_enum(live_net_text, "CaliperNetKind")
    live_snap_flags = parse_live_snap_flags(live_text)
    wire_structs = parse_wire_h_structs(wire_h_text)

    frame_tree = _parse_py(root, WIRE_FRAME_PY_REL)
    msg_tree = _parse_py(root, WIRE_MESSAGES_PY_REL)
    dv_tree = _parse_py(root, WIRE_DATAVIEW_PY_REL)
    ctl_tree = _parse_py(root, WIRE_CONTROLS_PY_REL)
    iv_tree = _parse_py(root, INTERVENTION_PY_REL)
    ctl_types_tree = _parse_py(root, CONTROLS_TYPES_PY_REL)
    interp_tree = _parse_py(root, INTERPRET_PY_REL)

    py_frame_consts = parse_py_constants(frame_tree)
    py_msg_specs = parse_py_dataclasses(msg_tree)
    py_view_entry_keys = extract_param_dict_keys(msg_tree, "_view_entry")
    py_dv_consts = parse_py_constants(dv_tree, seed=py_frame_consts)
    py_dv_obj_keys, py_dv_budget_keys, py_dv_axis_keys = extract_dataview_keys(dv_tree)
    py_ctl_consts = parse_py_constants(ctl_tree, seed=py_frame_consts)
    py_ctl_specs = parse_py_dataclasses(ctl_tree)
    py_details_keys = extract_param_dict_keys(ctl_tree, "_details")
    py_run_keys = extract_param_dict_keys(ctl_tree, "_run_obj")
    py_param_keys = extract_param_dict_keys(ctl_tree, "_param_entry")
    py_action_keys = extract_param_dict_keys(ctl_tree, "_action_entry")
    py_iv_consts = parse_py_constants(iv_tree)
    py_ctl_types_consts = parse_py_constants(ctl_types_tree)
    py_interp_consts = parse_py_constants(interp_tree)

    try:
        limits_raw = tomllib.loads(_read_text(root, LIMITS_TOML_REL))
    except tomllib.TOMLDecodeError as exc:
        raise SourceError(f"invalid TOML in {LIMITS_TOML_REL}: {exc}") from exc
    limits = limits_raw.get("limit")
    if not isinstance(limits, dict):
        raise SourceError(f"{LIMITS_TOML_REL} has no [limit] table")

    try:
        codes_raw = tomllib.loads(_read_text(root, CODES_TOML_REL))
    except tomllib.TOMLDecodeError as exc:
        raise SourceError(f"invalid TOML in {CODES_TOML_REL}: {exc}") from exc
    codes = codes_raw.get("entries")
    if not isinstance(codes, dict):
        raise SourceError(f"{CODES_TOML_REL} has no [entries] table")

    try:
        colors = json.loads(_read_text(root, SHARED_COLORS_REL))
    except json.JSONDecodeError as exc:
        raise SourceError(f"invalid JSON in {SHARED_COLORS_REL}: {exc}") from exc
    if not isinstance(colors, dict):
        raise SourceError(f"{SHARED_COLORS_REL} must be a JSON object")

    return Sources(
        c_ints=c_ints,
        c_strs=c_strs,
        net_kinds=net_kinds,
        live_snap_flags=live_snap_flags,
        wire_structs=wire_structs,
        py_frame_consts=py_frame_consts,
        py_msg_specs=py_msg_specs,
        py_view_entry_keys=py_view_entry_keys,
        py_dv_consts=py_dv_consts,
        py_dv_obj_keys=py_dv_obj_keys,
        py_dv_budget_keys=py_dv_budget_keys,
        py_dv_axis_keys=py_dv_axis_keys,
        py_ctl_consts=py_ctl_consts,
        py_ctl_specs=py_ctl_specs,
        py_details_keys=py_details_keys,
        py_run_keys=py_run_keys,
        py_param_keys=py_param_keys,
        py_action_keys=py_action_keys,
        py_iv_consts=py_iv_consts,
        py_ctl_types_consts=py_ctl_types_consts,
        py_interp_consts=py_interp_consts,
        limits=limits,
        codes=codes,
        colors=colors,
    )


def has_int(text: str, value: int) -> bool:
    plain = str(value)
    comma = f"{value:,}"
    for form in ({plain, comma}):
        if re.search(rf"(?<!\d){re.escape(form)}(?!\d)", text):
            return True
    return False


def has_token(text: str, token: str) -> bool:
    return f"`{token}`" in text or re.search(rf"(?<![A-Za-z0-9_]){re.escape(token)}(?![A-Za-z0-9_])", text) is not None


def _require_limit(src: Sources, problems: list[str], rel: str, line_no: int, limit_key: str, macro: str) -> int | None:
    entry = src.limits.get(limit_key)
    lim_val = entry.get("value") if isinstance(entry, dict) else None
    c_val = src.c_ints.get(macro)
    if not isinstance(lim_val, int):
        problems.append(f"{rel}:{line_no}: limit `{limit_key}` missing from {LIMITS_TOML_REL}")
        return c_val
    if c_val is None:
        problems.append(f"{rel}:{line_no}: macro `{macro}` missing from {LIVE_NET_H_REL}")
        return lim_val
    if lim_val != c_val:
        problems.append(
            f"{rel}:{line_no}: source drift between {LIMITS_TOML_REL} `{limit_key}` ({lim_val}) "
            f"and {LIVE_NET_H_REL} `{macro}` ({c_val})"
        )
    return c_val


def _require_limit_by_summary(
    src: Sources, problems: list[str], rel: str, line_no: int, summary_needle: str
) -> int | None:
    matches = [
        (key, entry)
        for key, entry in src.limits.items()
        if key.startswith("wire_")
        and isinstance(entry, dict)
        and entry.get("status") == "active"
        and summary_needle in str(entry.get("summary", ""))
    ]
    if len(matches) != 1:
        problems.append(
            f"{rel}:{line_no}: expected one active wire limit matching {summary_needle!r} in {LIMITS_TOML_REL}"
        )
        return None
    key, entry = matches[0]
    lim_val = entry.get("value")
    if not isinstance(lim_val, int):
        problems.append(f"{rel}:{line_no}: limit `{key}` has non-integer value in {LIMITS_TOML_REL}")
        return None
    copies = entry.get("copies")
    if isinstance(copies, list):
        for copy in copies:
            if isinstance(copy, dict) and copy.get("file") == LIVE_NET_H_REL:
                m_macro = MACRO_COPY_RE.search(str(copy.get("pattern", "")))
                if m_macro:
                    macro = m_macro.group(1)
                    c_val = src.c_ints.get(macro)
                    if c_val is None:
                        problems.append(f"{rel}:{line_no}: macro `{macro}` missing from {LIVE_NET_H_REL}")
                    elif c_val != lim_val:
                        problems.append(
                            f"{rel}:{line_no}: source drift between {LIMITS_TOML_REL} `{key}` ({lim_val}) "
                            f"and {LIVE_NET_H_REL} `{macro}` ({c_val})"
                        )
                    return c_val if c_val is not None else lim_val
    return lim_val


def _check_key_table(
    problems: list[str],
    rel: str,
    label: str,
    table: MdTable,
    expected_keys: set[str],
) -> dict[str, MdRow]:
    key_map = table.key_map()
    actual_keys = set(key_map)
    missing = sorted(expected_keys - actual_keys)
    extra = sorted(actual_keys - expected_keys)
    if missing:
        problems.append(f"{rel}:{table.start_line}: {label} table missing key(s): {', '.join(missing)}")
    if extra:
        problems.append(f"{rel}:{table.start_line}: {label} table has undocumented/extra key(s): {', '.join(extra)}")
    return key_map


def _check_u32_markers(
    problems: list[str],
    rel: str,
    label: str,
    key_map: dict[str, MdRow],
    py_spec: PyMessageSpec,
    cpp_struct: WireStruct | None,
    keys: tuple[str, ...],
) -> None:
    for key in keys:
        if key not in py_spec.u32_keys:
            problems.append(f"{rel}:{key_map[key].line_no if key in key_map else 1}: {label}.{key} missing _u32 check in Python codec")
        if cpp_struct is not None and key not in cpp_struct.u32_fields:
            problems.append(f"{rel}:{key_map[key].line_no if key in key_map else 1}: {label}.{key} is not uint32_t in {WIRE_H_REL}")
        row = key_map.get(key)
        if row is None or len(row.cells) < 2:
            continue
        if "uint32" not in row.cells[1].lower():
            problems.append(f"{rel}:{row.line_no}: {label}.{key} type column must include `uint32`")


def _check_message_section(
    doc: MdDoc,
    src: Sources,
    problems: list[str],
    cls_name: str,
    specs: dict[str, PyMessageSpec],
    *,
    section_title: str | None = None,
    ignore_keys: frozenset[str] = frozenset(),
) -> tuple[MdSection | None, dict[str, MdRow]]:
    title = section_title if section_title is not None else camel_to_snake(cls_name)
    sec = doc.find(title)
    if sec is None:
        problems.append(f"{doc.rel}:1: missing section `{title}` for `{cls_name}`")
        return None, {}
    if cls_name not in specs:
        problems.append(f"{doc.rel}:{sec.line_no}: dataclass `{cls_name}` missing from Python codec")
        return sec, {}
    if cls_name not in src.wire_structs:
        problems.append(f"{doc.rel}:{sec.line_no}: struct `{cls_name}` missing from {WIRE_H_REL}")
    if not sec.tables:
        problems.append(f"{doc.rel}:{sec.line_no}: section `{title}` has no key table")
        return sec, {}
    expected = set(specs[cls_name].meta_keys) - set(ignore_keys)
    key_map = _check_key_table(problems, doc.rel, title, sec.tables[0], expected)
    return sec, key_map


def check_connection_page(doc: MdDoc, src: Sources, problems: list[str]) -> None:
    hello_sec, hello_keys = _check_message_section(doc, src, problems, "Hello", src.py_msg_specs)
    _, welcome_keys = _check_message_section(doc, src, problems, "Welcome", src.py_msg_specs)
    _, bye_keys = _check_message_section(doc, src, problems, "Bye", src.py_msg_specs)
    _, err_keys = _check_message_section(doc, src, problems, "Error", src.py_msg_specs)
    _, ping_keys = _check_message_section(
        doc, src, problems, "Ping", src.py_msg_specs, section_title="ping and pong"
    )
    _check_message_section(
        doc, src, problems, "Pong", src.py_msg_specs, section_title="ping and pong"
    )
    sess_sec, _ = _check_message_section(doc, src, problems, _SESSIONS_CLS, src.py_msg_specs)
    _check_message_section(doc, src, problems, "Attach", src.py_msg_specs)

    role_viewer = src.c_strs.get("CALIPER_NET_ROLE_VIEWER")
    role_producer = src.c_strs.get("CALIPER_NET_ROLE_PRODUCER")
    role_hub = src.c_strs.get("CALIPER_NET_ROLE_HUB")
    if hello_keys.get("role"):
        row = hello_keys["role"]
        for tok in (role_viewer, role_producer):
            if not tok or not has_token(row.cells[2], tok):
                problems.append(f"{doc.rel}:{row.line_no}: hello.role must list `{tok}`")
    if welcome_keys.get("role"):
        row = welcome_keys["role"]
        for tok in (role_producer, role_hub):
            if not tok or not has_token(row.cells[2], tok):
                problems.append(f"{doc.rel}:{row.line_no}: welcome.role must list `{tok}`")

    if bye_keys.get("reason"):
        row = bye_keys["reason"]
        for macro in (
            "CALIPER_NET_BYE_NORMAL",
            "CALIPER_NET_BYE_SHUTDOWN",
            "CALIPER_NET_BYE_CANCELLED",
            "CALIPER_NET_BYE_REPLACED",
            "CALIPER_NET_BYE_ERROR",
        ):
            val = src.c_strs.get(macro)
            if not val or not has_token(row.cells[2], val):
                problems.append(f"{doc.rel}:{row.line_no}: bye.reason must list `{val}` ({macro})")

    cap_session_ends = src.c_strs.get("CALIPER_NET_CAP_SESSION_ENDS")
    if not cap_session_ends:
        problems.append(f"{doc.rel}:1: macro `CALIPER_NET_CAP_SESSION_ENDS` missing from {LIVE_NET_H_REL}")
    else:
        for label, row in (
            ("hello.capabilities", hello_keys.get("capabilities")),
            ("welcome.capabilities", welcome_keys.get("capabilities")),
        ):
            if row is not None and not has_token(row.cells[2], cap_session_ends):
                problems.append(f"{doc.rel}:{row.line_no}: {label} must mention `{cap_session_ends}`")

    if hello_sec is not None and hello_keys.get("session"):
        row = hello_keys["session"]
        id_max = _require_limit_by_summary(src, problems, doc.rel, row.line_no, "session identifier")
        if id_max is not None and not (has_int(row.cells[2], 1) and has_int(row.cells[2], id_max)):
            problems.append(f"{doc.rel}:{row.line_no}: hello.session id bound must be 1 to {id_max}")
        ident = src.wire_structs.get("Identity")
        if ident is not None:
            for field_name in sorted(ident.fields):
                if not has_token(row.cells[2], field_name):
                    problems.append(f"{doc.rel}:{row.line_no}: hello.session missing identity key `{field_name}`")

    if "Error" in src.py_msg_specs:
        _check_u32_markers(
            problems,
            doc.rel,
            "error",
            err_keys,
            src.py_msg_specs["Error"],
            src.wire_structs.get("Error"),
            ("in_reply_to", "request_id", "sub"),
        )
    if "Ping" in src.py_msg_specs:
        _check_u32_markers(
            problems,
            doc.rel,
            "ping",
            ping_keys,
            src.py_msg_specs["Ping"],
            src.wire_structs.get("Ping"),
            ("nonce",),
        )

    if sess_sec is not None:
        if len(sess_sec.tables) < 2:
            problems.append(f"{doc.rel}:{sess_sec.line_no}: missing entry key table")
        else:
            entry_keys = _check_key_table(
                problems, doc.rel, "entry", sess_sec.tables[1], {"state", "end", "views", "capabilities"}
            )
            state_row = entry_keys.get("state")
            if state_row is not None:
                for macro in ("CALIPER_NET_RUN_LIVE", "CALIPER_NET_RUN_ENDED", "CALIPER_NET_RUN_LOST"):
                    val = src.c_strs.get(macro)
                    if not val or not has_token(state_row.cells[2], val):
                        problems.append(f"{doc.rel}:{state_row.line_no}: state row must list `{val}` ({macro})")
                if cap_session_ends and not has_token(state_row.cells[2], cap_session_ends):
                    problems.append(f"{doc.rel}:{state_row.line_no}: state row must mention `{cap_session_ends}`")
            end_row = entry_keys.get("end")
            if end_row is not None and cap_session_ends:
                for macro in ("CALIPER_NET_RUN_LIVE", "CALIPER_NET_RUN_ENDED", "CALIPER_NET_RUN_LOST"):
                    val = src.c_strs.get(macro)
                    if val and not has_token(end_row.cells[2], val):
                        problems.append(f"{doc.rel}:{end_row.line_no}: end row must specify coupling for `{val}`")
        ident = src.wire_structs.get("Identity")
        if ident is not None:
            prose = sess_sec.full_text()
            for field_name in sorted(ident.fields):
                if not has_token(prose, field_name):
                    problems.append(f"{doc.rel}:{sess_sec.line_no}: entry identity keys missing `{field_name}`")


def check_data_page(doc: MdDoc, src: Sources, problems: list[str]) -> None:
    views_sec, views_keys = _check_message_section(
        doc,
        src,
        problems,
        _VIEWS_CLS,
        src.py_msg_specs,
        ignore_keys=V32_DATA_EXT_KEYS[_VIEWS_CLS],
    )
    snap_sec, snap_keys = _check_message_section(
        doc,
        src,
        problems,
        "Snapshot",
        src.py_msg_specs,
        ignore_keys=V32_DATA_EXT_KEYS["Snapshot"],
    )
    series_sec, _ = _check_message_section(
        doc,
        src,
        problems,
        "Series",
        src.py_msg_specs,
        ignore_keys=V32_DATA_EXT_KEYS["Series"],
    )
    _, event_keys = _check_message_section(doc, src, problems, "Event", src.py_msg_specs)

    if views_sec is not None:
        list_row = views_keys.get(camel_to_snake(_VIEWS_CLS))
        if list_row is not None:
            max_count = _require_limit_by_summary(src, problems, doc.rel, list_row.line_no, "advertises")
            if max_count is not None and not has_int(list_row.cells[2], max_count):
                problems.append(f"{doc.rel}:{list_row.line_no}: entry count cap must state {max_count}")
        if len(views_sec.tables) < 2:
            problems.append(f"{doc.rel}:{views_sec.line_no}: missing per-entry key table")
        else:
            expected_entry = set(src.py_view_entry_keys) - {"recorded", "sample_rate"}
            entry_keys = _check_key_table(problems, doc.rel, "entry", views_sec.tables[1], expected_entry)
            name_row = entry_keys.get("name")
            if name_row is not None:
                name_max = _require_limit(src, problems, doc.rel, name_row.line_no, "wire_name_max", "CALIPER_NET_NAME_MAX")
                if name_max is not None and not (has_int(name_row.cells[2], 1) and has_int(name_row.cells[2], name_max)):
                    problems.append(f"{doc.rel}:{name_row.line_no}: name bound must be 1 to {name_max}")
            kind_row = entry_keys.get("kind")
            if kind_row is not None:
                for macro, kind_id in sorted(src.net_kinds.items(), key=lambda kv: kv[1]):
                    label = macro.removeprefix("CALIPER_NET_KIND_").lower()
                    if not re.search(rf"\b{kind_id}\s+{re.escape(label)}\b", kind_row.cells[2]):
                        problems.append(
                            f"{doc.rel}:{kind_row.line_no}: kind row missing `{kind_id} {label}` from CaliperNetKind"
                        )
                for macro, label in (
                    ("CALIPER_NET_KIND_SCENE", "scene"),
                    ("CALIPER_NET_KIND_TEXT", "text"),
                    ("CALIPER_NET_KIND_BARS", "bars"),
                    ("CALIPER_NET_KIND_AUDIO", "audio"),
                ):
                    kid = src.c_ints.get(macro)
                    if kid is None:
                        problems.append(f"{doc.rel}:{kind_row.line_no}: macro `{macro}` missing from {LIVE_NET_H_REL}")
                    elif not re.search(rf"\b{kid}\s+{re.escape(label)}\b", kind_row.cells[2]):
                        problems.append(f"{doc.rel}:{kind_row.line_no}: kind row missing 3.2 kind `{kid} {label}`")

    if snap_sec is not None and "Snapshot" in src.py_msg_specs:
        snap_spec = src.py_msg_specs["Snapshot"]
        for opt_key in ("axes", "points_dims", "label_count"):
            if opt_key not in snap_spec.opt_keys:
                problems.append(
                    f"{doc.rel}:{snap_sec.line_no}: Snapshot.{opt_key} is not decoded via _opt in {WIRE_MESSAGES_PY_REL}"
                )
            row = snap_keys.get(opt_key)
            if row is not None and "optional" not in row.cells[1].lower():
                problems.append(f"{doc.rel}:{row.line_no}: snapshot.{opt_key} must be marked optional")

        cmap_row = snap_keys.get("colormap")
        if cmap_row is not None:
            cm_section = src.colors.get("colormaps")
            entries = cm_section.get("entries") if isinstance(cm_section, dict) else None
            if not isinstance(entries, list):
                problems.append(f"{doc.rel}:{cmap_row.line_no}: missing colormaps.entries in {SHARED_COLORS_REL}")
            else:
                live_cmaps = [e for e in entries if isinstance(e, dict) and e.get("live_wire_v3")]
                json_ids = {e["id"] for e in live_cmaps if isinstance(e.get("id"), int)}
                c_cmap_ids = {
                    val for name, val in src.c_ints.items() if name.startswith("CALIPER_NET_COLORMAP_")
                }
                if json_ids != c_cmap_ids:
                    problems.append(
                        f"{doc.rel}:{cmap_row.line_no}: colormap IDs in {SHARED_COLORS_REL} ({sorted(json_ids)}) "
                        f"differ from {LIVE_NET_H_REL} ({sorted(c_cmap_ids)})"
                    )
                if live_cmaps:
                    max_id = len(live_cmaps) - 1
                    if not re.search(rf"\b0\s+to\s+{max_id}\b", cmap_row.cells[2]):
                        problems.append(
                            f"{doc.rel}:{cmap_row.line_no}: snapshot.colormap range must state `0 to {max_id}`"
                        )
                    zero_name = next((e.get("name") for e in live_cmaps if e.get("id") == 0), None)
                    if isinstance(zero_name, str) and zero_name not in cmap_row.cells[2]:
                        problems.append(
                            f"{doc.rel}:{cmap_row.line_no}: snapshot.colormap must name `{zero_name}` as colormap 0"
                        )

        cat_palette = src.colors.get("categorical_palette")
        if isinstance(cat_palette, list):
            palette_len = len(cat_palette)
            if not has_int(snap_sec.full_text(), palette_len):
                problems.append(
                    f"{doc.rel}:{snap_sec.line_no}: snapshot prose must state {palette_len}-color categorical palette"
                )

        flags_row = snap_keys.get("flags")
        if flags_row is not None:
            flag_pairs = (
                ("CALIPER_LIVE_SNAP_AUTO_VMIN", "CALIPER_NET_SNAP_AUTO_VMIN"),
                ("CALIPER_LIVE_SNAP_AUTO_VMAX", "CALIPER_NET_SNAP_AUTO_VMAX"),
                ("CALIPER_LIVE_SNAP_RAW", "CALIPER_NET_SNAP_RAW"),
            )
            for live_macro, net_macro in flag_pairs:
                lv = src.live_snap_flags.get(live_macro)
                nv = src.c_ints.get(net_macro)
                if lv is None:
                    problems.append(f"{doc.rel}:{flags_row.line_no}: missing `{live_macro}` in {LIVE_H_REL}")
                elif nv is None:
                    problems.append(f"{doc.rel}:{flags_row.line_no}: missing `{net_macro}` in {LIVE_NET_H_REL}")
                elif lv != nv:
                    problems.append(
                        f"{doc.rel}:{flags_row.line_no}: flag drift between `{live_macro}` ({lv}) and `{net_macro}` ({nv})"
                    )
                if lv is not None and not re.search(rf"(?<!\d){lv}:", flags_row.cells[2]):
                    problems.append(f"{doc.rel}:{flags_row.line_no}: snapshot.flags missing bit `{lv}` ({live_macro})")

        stats_row = snap_keys.get("stats")
        if stats_row is not None:
            max_stats = _require_limit(src, problems, doc.rel, stats_row.line_no, "wire_max_stats", "CALIPER_NET_MAX_STATS")
            if max_stats is not None and not has_int(stats_row.cells[2], max_stats):
                problems.append(f"{doc.rel}:{stats_row.line_no}: snapshot.stats must state max {max_stats}")

    if series_sec is not None:
        max_vals = _require_limit(
            src, problems, doc.rel, series_sec.line_no, "wire_series_max_values", "CALIPER_NET_SERIES_MAX_VALUES"
        )
        if max_vals is not None and not has_int(series_sec.full_text(), max_vals):
            problems.append(f"{doc.rel}:{series_sec.line_no}: series section must state max {max_vals:,} values")

    if event_keys.get("type"):
        row = event_keys["type"]
        for macro in ("CALIPER_NET_EVENT_SELECT", "CALIPER_NET_EVENT_PICK", "CALIPER_NET_EVENT_HOVER"):
            val = src.c_strs.get(macro)
            if not val or not has_token(row.cells[2], val):
                problems.append(f"{doc.rel}:{row.line_no}: event.type must list `{val}` ({macro})")

    events_sec = doc.find("Events")
    if events_sec is None:
        problems.append(f"{doc.rel}:1: missing section `Events`")
    else:
        events_text = events_sec.full_text()
        max_indices = _require_limit(
            src, problems, doc.rel, events_sec.line_no, "wire_max_event_indices", "CALIPER_NET_MAX_EVENT_INDICES"
        )
        if max_indices is not None and not has_int(events_text, max_indices):
            problems.append(f"{doc.rel}:{events_sec.line_no}: Events must state max {max_indices:,} selected items")
        max_queued = _require_limit(
            src, problems, doc.rel, events_sec.line_no, "wire_max_queued_events", "CALIPER_NET_MAX_QUEUED_EVENTS"
        )
        if max_queued is not None and not has_int(events_text, max_queued):
            problems.append(f"{doc.rel}:{events_sec.line_no}: Events must state max {max_queued} unread events")


def check_data_view_page(doc: MdDoc, src: Sources, problems: list[str]) -> None:
    sub_sec, sub_keys = _check_message_section(doc, src, problems, "Subscribe", src.py_msg_specs)
    _, unsub_keys = _check_message_section(doc, src, problems, "Unsubscribe", src.py_msg_specs)
    _, vr_keys = _check_message_section(doc, src, problems, "ViewRequest", src.py_msg_specs)
    _, vrep_keys = _check_message_section(doc, src, problems, "ViewReply", src.py_msg_specs)

    for cls_name, keys, u32_fields in (
        ("Subscribe", sub_keys, ("sub", "request_id")),
        ("Unsubscribe", unsub_keys, ("sub",)),
        ("ViewRequest", vr_keys, ("request_id", "sub")),
        ("ViewReply", vrep_keys, ("request_id", "sub")),
    ):
        if cls_name in src.py_msg_specs:
            _check_u32_markers(
                problems,
                doc.rel,
                camel_to_snake(cls_name),
                keys,
                src.py_msg_specs[cls_name],
                src.wire_structs.get(cls_name),
                u32_fields,
            )

    if sub_sec is not None:
        rate_row = sub_keys.get("max_rate")
        if rate_row is not None:
            def_rate = _require_limit(
                src, problems, doc.rel, rate_row.line_no, "wire_default_rate_hz", "CALIPER_NET_DEFAULT_RATE_HZ"
            )
            lim_rate = _require_limit(
                src, problems, doc.rel, rate_row.line_no, "wire_limit_rate_hz", "CALIPER_NET_LIMIT_RATE_HZ"
            )
            if def_rate is not None and not has_int(rate_row.cells[2], def_rate):
                problems.append(f"{doc.rel}:{rate_row.line_no}: subscribe.max_rate must state default {def_rate}")
            if lim_rate is not None and not has_int(rate_row.cells[2], lim_rate):
                problems.append(f"{doc.rel}:{rate_row.line_no}: subscribe.max_rate must state limit {lim_rate}")
        max_subs = _require_limit(
            src, problems, doc.rel, sub_sec.line_no, "wire_max_subscriptions", "CALIPER_NET_MAX_SUBSCRIPTIONS"
        )
        if max_subs is not None and not has_int(sub_sec.full_text(), max_subs):
            problems.append(f"{doc.rel}:{sub_sec.line_no}: subscribe prose must state max {max_subs} subscriptions")

    sources_sec = doc.find("View Sources")
    if sources_sec is None or not sources_sec.tables:
        problems.append(f"{doc.rel}:1: missing section or table `View Sources`")
    else:
        src_struct = src.wire_structs.get("SourceInfo")
        expected_src_keys = src_struct.fields if src_struct is not None else {"name", "dims", "dtype"}
        src_keys = _check_key_table(problems, doc.rel, "View Sources", sources_sec.tables[0], expected_src_keys)
        name_row = src_keys.get("name")
        if name_row is not None:
            name_max = _require_limit(src, problems, doc.rel, name_row.line_no, "wire_name_max", "CALIPER_NET_NAME_MAX")
            if name_max is not None and not (has_int(name_row.cells[2], 1) and has_int(name_row.cells[2], name_max)):
                problems.append(f"{doc.rel}:{name_row.line_no}: View Sources name bound must be 1 to {name_max}")
        dims_row = src_keys.get("dims")
        if dims_row is not None:
            max_dims = _require_limit(src, problems, doc.rel, dims_row.line_no, "wire_max_dims", "CALIPER_NET_MAX_DIMS")
            if max_dims is not None and not has_int(dims_row.cells[2], max_dims):
                problems.append(f"{doc.rel}:{dims_row.line_no}: View Sources dims must state max {max_dims}")
        max_sources = _require_limit(
            src, problems, doc.rel, sources_sec.line_no, "wire_max_sources", "CALIPER_NET_MAX_SOURCES"
        )
        if max_sources is not None and not has_int(sources_sec.full_text(), max_sources):
            problems.append(f"{doc.rel}:{sources_sec.line_no}: View Sources prose must state max {max_sources} sources")

    dv_sec = doc.find("Data View Object")
    if dv_sec is None or len(dv_sec.tables) < 2:
        problems.append(f"{doc.rel}:1: missing `Data View Object` key and budget tables")
    else:
        dv_keys = _check_key_table(problems, doc.rel, "Data View Object", dv_sec.tables[0], src.py_dv_obj_keys)
        reduce_row = dv_keys.get("reduce")
        if reduce_row is not None:
            c_reduces = {
                val for name, val in src.c_strs.items() if name.startswith("CALIPER_NET_REDUCE_")
            }
            py_reduces = src.py_frame_consts.get("REDUCE_OPS")
            if isinstance(py_reduces, tuple) and set(py_reduces) != c_reduces:
                problems.append(
                    f"{doc.rel}:{reduce_row.line_no}: REDUCE_OPS drift between {LIVE_NET_H_REL} and {WIRE_FRAME_PY_REL}"
                )
            for op in sorted(c_reduces):
                if not has_token(reduce_row.cells[2], op):
                    problems.append(f"{doc.rel}:{reduce_row.line_no}: Data View Object reduce missing `{op}`")

        budget_keys = _check_key_table(problems, doc.rel, "Budget", dv_sec.tables[1], src.py_dv_budget_keys)
        ext_row = budget_keys.get("max_extent")
        if ext_row is not None and len(ext_row.cells) >= 4:
            def_ext = _require_limit(
                src, problems, doc.rel, ext_row.line_no, "wire_default_max_extent", "CALIPER_NET_DEFAULT_MAX_EXTENT"
            )
            lim_ext = _require_limit(
                src, problems, doc.rel, ext_row.line_no, "wire_limit_max_extent", "CALIPER_NET_LIMIT_MAX_EXTENT"
            )
            if def_ext is not None and not has_int(ext_row.cells[2], def_ext):
                problems.append(f"{doc.rel}:{ext_row.line_no}: budget.max_extent default must be {def_ext}")
            if lim_ext is not None and not has_int(ext_row.cells[3], lim_ext):
                problems.append(f"{doc.rel}:{ext_row.line_no}: budget.max_extent limit must be {lim_ext}")

        pool_row = budget_keys.get("pool")
        if pool_row is not None and len(pool_row.cells) >= 5:
            c_pools = {val for name, val in src.c_strs.items() if name.startswith("CALIPER_NET_POOL_")}
            py_pools = src.py_frame_consts.get("POOL_OPS")
            if isinstance(py_pools, tuple) and set(py_pools) != c_pools:
                problems.append(
                    f"{doc.rel}:{pool_row.line_no}: POOL_OPS drift between {LIVE_NET_H_REL} and {WIRE_FRAME_PY_REL}"
                )
            for op in sorted(c_pools):
                if not has_token(pool_row.cells[4], op):
                    problems.append(f"{doc.rel}:{pool_row.line_no}: budget.pool missing `{op}`")

        pts_row = budget_keys.get("max_points")
        if pts_row is not None and len(pts_row.cells) >= 4:
            def_pts = _require_limit(
                src, problems, doc.rel, pts_row.line_no, "wire_default_max_points", "CALIPER_NET_DEFAULT_MAX_POINTS"
            )
            lim_pts = _require_limit(
                src, problems, doc.rel, pts_row.line_no, "wire_limit_max_points", "CALIPER_NET_LIMIT_MAX_POINTS"
            )
            if def_pts is not None and not has_int(pts_row.cells[2], def_pts):
                problems.append(f"{doc.rel}:{pts_row.line_no}: budget.max_points default must be {def_pts:,}")
            if lim_pts is not None and not has_int(pts_row.cells[3], lim_pts):
                problems.append(f"{doc.rel}:{pts_row.line_no}: budget.max_points limit must be {lim_pts:,}")

    res_sec = doc.find("Data View Resolution")
    if res_sec is None:
        problems.append(f"{doc.rel}:1: missing section `Data View Resolution`")
    else:
        res_text = res_sec.full_text()
        max_frame = _require_limit(
            src, problems, doc.rel, res_sec.line_no, "wire_max_frame_bytes", "CALIPER_NET_MAX_FRAME_BYTES"
        )
        max_meta = _require_limit(
            src, problems, doc.rel, res_sec.line_no, "wire_max_meta_bytes", "CALIPER_NET_MAX_META_BYTES"
        )
        max_sections = _require_limit(
            src, problems, doc.rel, res_sec.line_no, "wire_max_sections", "CALIPER_NET_MAX_SECTIONS"
        )
        header_bytes = src.c_ints.get("CALIPER_NET_HEADER_BYTES")
        align_bytes = src.c_ints.get("CALIPER_NET_SECTION_ALIGN")
        py_payload = src.py_dv_consts.get("MAX_PAYLOAD_BYTES")
        if (
            max_frame is not None
            and max_meta is not None
            and max_sections is not None
            and header_bytes is not None
            and align_bytes is not None
        ):
            expected_bytes = max_frame - max_meta - header_bytes - max_sections * (4 + align_bytes - 1)
            if isinstance(py_payload, int) and py_payload != expected_bytes:
                problems.append(
                    f"{doc.rel}:{res_sec.line_no}: MAX_PAYLOAD_BYTES in {WIRE_DATAVIEW_PY_REL} ({py_payload}) "
                    f"differs from {LIVE_NET_H_REL} calculation ({expected_bytes})"
                )
            expected_cells = expected_bytes // 4
            if not has_int(res_text, expected_bytes):
                problems.append(
                    f"{doc.rel}:{res_sec.line_no}: Data View Resolution must state max payload {expected_bytes:,} bytes"
                )
            if not has_int(res_text, expected_cells):
                problems.append(
                    f"{doc.rel}:{res_sec.line_no}: Data View Resolution must state max {expected_cells:,} f32 cells"
                )

    axes_sec = doc.find("Payload Axes")
    if axes_sec is None or not axes_sec.tables:
        problems.append(f"{doc.rel}:1: missing section or table `Payload Axes`")
    else:
        _check_key_table(problems, doc.rel, "Payload Axes", axes_sec.tables[0], src.py_dv_axis_keys)


def check_selection_page(doc: MdDoc, src: Sources, problems: list[str]) -> None:
    sel_sec, sel_keys = _check_message_section(doc, src, problems, "Selection", src.py_ctl_specs)

    spaces_sec = doc.find("Item Spaces")
    if spaces_sec is None:
        problems.append(f"{doc.rel}:1: missing section `Item Spaces`")
    else:
        max_spaces = _require_limit(
            src, problems, doc.rel, spaces_sec.line_no, "wire_max_item_spaces", "CALIPER_NET_MAX_ITEM_SPACES"
        )
        if max_spaces is not None and not has_int(spaces_sec.full_text(), max_spaces):
            problems.append(f"{doc.rel}:{spaces_sec.line_no}: Item Spaces must state max {max_spaces} item spaces")

    flow_sec = doc.find("Selection Flow")
    if flow_sec is None:
        problems.append(f"{doc.rel}:1: missing section `Selection Flow`")
    else:
        max_items = _require_limit(
            src, problems, doc.rel, flow_sec.line_no, "wire_max_event_indices", "CALIPER_NET_MAX_EVENT_INDICES"
        )
        if max_items is not None and not has_int(flow_sec.full_text(), max_items):
            problems.append(f"{doc.rel}:{flow_sec.line_no}: Selection Flow must state max {max_items:,} items")

    details_sec = doc.find("Item Details")
    if details_sec is None or not details_sec.tables:
        problems.append(f"{doc.rel}:1: missing section or table `Item Details`")
    else:
        det_keys = _check_key_table(problems, doc.rel, "Item Details", details_sec.tables[0], src.py_details_keys)
        name_max = _require_limit(src, problems, doc.rel, details_sec.line_no, "wire_name_max", "CALIPER_NET_NAME_MAX")
        max_fields = _require_limit(
            src, problems, doc.rel, details_sec.line_no, "wire_max_detail_fields", "CALIPER_NET_MAX_DETAIL_FIELDS"
        )
        max_det_items = _require_limit(
            src, problems, doc.rel, details_sec.line_no, "wire_max_detail_items", "CALIPER_NET_MAX_DETAIL_ITEMS"
        )
        max_det_text = _require_limit(
            src, problems, doc.rel, details_sec.line_no, "wire_detail_text_max", "CALIPER_NET_DETAIL_TEXT_MAX"
        )
        timeout_ms = _require_limit(
            src, problems, doc.rel, details_sec.line_no, "wire_details_timeout_ms", "CALIPER_NET_DETAILS_TIMEOUT_MS"
        )
        if det_keys.get("fields"):
            row = det_keys["fields"]
            if max_fields is not None and not has_int(row.cells[2], max_fields):
                problems.append(f"{doc.rel}:{row.line_no}: details.fields must state max {max_fields}")
            if name_max is not None and not (has_int(row.cells[2], 1) and has_int(row.cells[2], name_max)):
                problems.append(f"{doc.rel}:{row.line_no}: details.fields must state 1 to {name_max} bytes")
        if det_keys.get("items"):
            row = det_keys["items"]
            if max_det_items is not None and not has_int(row.cells[2], max_det_items):
                problems.append(f"{doc.rel}:{row.line_no}: details.items must state max {max_det_items}")
        if det_keys.get("values"):
            row = det_keys["values"]
            if max_det_text is not None and not has_int(row.cells[2], max_det_text):
                problems.append(f"{doc.rel}:{row.line_no}: details.values must state max {max_det_text} bytes")
        if timeout_ms is not None and not has_int(details_sec.full_text(), timeout_ms // 1000):
            problems.append(f"{doc.rel}:{details_sec.line_no}: Item Details must state {timeout_ms // 1000} seconds")

    if sel_sec is not None:
        name_max = _require_limit(src, problems, doc.rel, sel_sec.line_no, "wire_name_max", "CALIPER_NET_NAME_MAX")
        max_sel = _require_limit(
            src, problems, doc.rel, sel_sec.line_no, "wire_max_event_indices", "CALIPER_NET_MAX_EVENT_INDICES"
        )
        text_max = _require_limit(src, problems, doc.rel, sel_sec.line_no, "wire_text_max", "CALIPER_NET_TEXT_MAX")
        for key in ("space", "view"):
            row = sel_keys.get(key)
            if row is not None and name_max is not None:
                if not (has_int(row.cells[2], 1) and has_int(row.cells[2], name_max)):
                    problems.append(f"{doc.rel}:{row.line_no}: selection.{key} must state 1 to {name_max} bytes")
        if sel_keys.get("items") and max_sel is not None:
            row = sel_keys["items"]
            if not has_int(row.cells[2], max_sel):
                problems.append(f"{doc.rel}:{row.line_no}: selection.items must state max {max_sel:,}")
        if sel_keys.get("details_error") and text_max is not None:
            row = sel_keys["details_error"]
            if not has_int(row.cells[2], text_max):
                problems.append(f"{doc.rel}:{row.line_no}: selection.details_error must state max {text_max:,} bytes")


def check_control_page(doc: MdDoc, src: Sources, problems: list[str]) -> None:
    ctls_sec, ctls_keys = _check_message_section(
        doc,
        src,
        problems,
        "Controls",
        src.py_ctl_specs,
        ignore_keys=frozenset({"interventions"}),
    )
    ctl_sec, ctl_keys = _check_message_section(doc, src, problems, "Control", src.py_ctl_specs)
    rep_sec, rep_keys = _check_message_section(doc, src, problems, "ControlReply", src.py_ctl_specs)

    if "Control" in src.py_ctl_specs:
        _check_u32_markers(
            problems,
            doc.rel,
            "control",
            ctl_keys,
            src.py_ctl_specs["Control"],
            src.wire_structs.get("Control"),
            ("request_id", "count"),
        )
    if "ControlReply" in src.py_ctl_specs:
        _check_u32_markers(
            problems,
            doc.rel,
            "control_reply",
            rep_keys,
            src.py_ctl_specs["ControlReply"],
            src.wire_structs.get("ControlReply"),
            ("request_id",),
        )

    c_run_states = {
        src.c_strs[m]
        for m in (
            "CALIPER_NET_RUN_NONE",
            "CALIPER_NET_RUN_RUNNING",
            "CALIPER_NET_RUN_PAUSING",
            "CALIPER_NET_RUN_PAUSED",
            "CALIPER_NET_RUN_STEPPING",
            "CALIPER_NET_RUN_FINISHED",
        )
        if m in src.c_strs
    }
    py_run_states = src.py_ctl_consts.get("RUN_STATES")
    if isinstance(py_run_states, tuple) and set(py_run_states) != c_run_states:
        problems.append(f"{doc.rel}:1: RUN_STATES drift between {LIVE_NET_H_REL} and {WIRE_CONTROLS_PY_REL}")

    c_param_types = {val for name, val in src.c_strs.items() if name.startswith("CALIPER_NET_PARAM_")}
    py_param_types = src.py_ctl_consts.get("PARAM_TYPES")
    if isinstance(py_param_types, tuple) and set(py_param_types) != c_param_types:
        problems.append(f"{doc.rel}:1: PARAM_TYPES drift between {LIVE_NET_H_REL} and {WIRE_CONTROLS_PY_REL}")

    c_ops = {val for name, val in src.c_strs.items() if name.startswith("CALIPER_NET_OP_")}
    py_ops = src.py_ctl_consts.get("OPS")
    if isinstance(py_ops, tuple) and set(py_ops) != c_ops:
        problems.append(f"{doc.rel}:1: OPS drift between {LIVE_NET_H_REL} and {WIRE_CONTROLS_PY_REL}")

    c_statuses = {
        src.c_strs[m]
        for m in ("CALIPER_NET_STATUS_OK", "CALIPER_NET_STATUS_QUEUED", "CALIPER_NET_STATUS_ERROR")
        if m in src.c_strs
    }
    py_statuses = src.py_ctl_consts.get("STATUSES")
    if isinstance(py_statuses, tuple) and set(py_statuses) != c_statuses:
        problems.append(f"{doc.rel}:1: STATUSES drift between {LIVE_NET_H_REL} and {WIRE_CONTROLS_PY_REL}")

    pause_sec = doc.find("Pause, Resume and Step")
    if pause_sec is None or not pause_sec.tables:
        problems.append(f"{doc.rel}:1: missing section or table `Pause, Resume and Step`")
    else:
        _check_key_table(problems, doc.rel, "Run states", pause_sec.tables[0], c_run_states)

    full_doc_text = "\n".join(sec.full_text() for sec in doc.sections)
    for cap_macro in (
        "CALIPER_NET_CAP_CONTROLS",
        "CALIPER_NET_CAP_TEXT_PARAMS",
        "CALIPER_NET_CAP_INTERVENTIONS",
        "CALIPER_NET_CAP_INTERPRETATION",
        "CALIPER_NET_CAP_FINISHED_RUNS",
    ):
        cap_val = src.c_strs.get(cap_macro)
        if not cap_val:
            problems.append(f"{doc.rel}:1: macro `{cap_macro}` missing from {LIVE_NET_H_REL}")
        elif not has_token(full_doc_text, cap_val):
            problems.append(f"{doc.rel}:1: capability `{cap_val}` ({cap_macro}) missing from page")

    name_max = _require_limit(src, problems, doc.rel, 1, "wire_name_max", "CALIPER_NET_NAME_MAX")
    text_max = _require_limit(src, problems, doc.rel, 1, "wire_text_max", "CALIPER_NET_TEXT_MAX")
    param_text_max = _require_limit(src, problems, doc.rel, 1, "wire_param_text_max", "CALIPER_NET_PARAM_TEXT_MAX")
    max_params = _require_limit(src, problems, doc.rel, 1, "wire_max_params", "CALIPER_NET_MAX_PARAMS")
    max_actions = _require_limit(src, problems, doc.rel, 1, "wire_max_actions", "CALIPER_NET_MAX_ACTIONS")
    max_choices = _require_limit(src, problems, doc.rel, 1, "wire_max_choices", "CALIPER_NET_MAX_CHOICES")
    ctl_rate = _require_limit(src, problems, doc.rel, 1, "wire_control_rate_hz", "CALIPER_NET_CONTROL_RATE_HZ")
    action_wait_ms = _require_limit(src, problems, doc.rel, 1, "wire_action_wait_ms", "CALIPER_NET_ACTION_WAIT_MS")
    reply_wait_ms = _require_limit(src, problems, doc.rel, 1, "wire_reply_wait_ms", "CALIPER_NET_REPLY_WAIT_MS")
    point_max = _require_limit(src, problems, doc.rel, 1, "program_point_max", "CALIPER_NET_POINT_MAX")
    max_points_listed = _require_limit(
        src, problems, doc.rel, 1, "program_max_points_listed", "CALIPER_NET_MAX_POINTS_LISTED"
    )
    max_interventions = _require_limit(
        src, problems, doc.rel, 1, "program_max_interventions", "CALIPER_NET_MAX_INTERVENTIONS"
    )
    interp_max_bytes = _require_limit(
        src, problems, doc.rel, 1, "wire_interpret_max_bytes", "CALIPER_NET_INTERPRET_MAX_BYTES"
    )

    iv_max_bytes = src.py_iv_consts.get("MAX_BYTES")
    ip_max_bytes = src.py_interp_consts.get("MAX_BYTES")
    if interp_max_bytes is not None:
        if isinstance(iv_max_bytes, int) and iv_max_bytes != interp_max_bytes:
            problems.append(
                f"{doc.rel}:1: MAX_BYTES drift between {INTERVENTION_PY_REL} ({iv_max_bytes}) "
                f"and {LIVE_NET_H_REL} ({interp_max_bytes})"
            )
        if isinstance(ip_max_bytes, int) and ip_max_bytes != interp_max_bytes:
            problems.append(
                f"{doc.rel}:1: MAX_BYTES drift between {INTERPRET_PY_REL} ({ip_max_bytes}) "
                f"and {LIVE_NET_H_REL} ({interp_max_bytes})"
            )

    params_sec = doc.find("Parameters")
    if params_sec is not None and param_text_max is not None:
        if not has_int(params_sec.full_text(), param_text_max):
            problems.append(f"{doc.rel}:{params_sec.line_no}: Parameters must state max {param_text_max:,} text bytes")

    actions_sec = doc.find("Actions")
    if actions_sec is not None and action_wait_ms is not None:
        wait_min = action_wait_ms // 60_000
        if not (has_int(actions_sec.full_text(), wait_min) and "CALIPER_NET_ACTION_WAIT_MS" in actions_sec.full_text()):
            problems.append(
                f"{doc.rel}:{actions_sec.line_no}: Actions must state {wait_min} minutes (`CALIPER_NET_ACTION_WAIT_MS`)"
            )

    hub_sec = doc.find("Hub Forwarding")
    if hub_sec is not None:
        hub_text = hub_sec.full_text()
        if reply_wait_ms is not None:
            wait_s = reply_wait_ms // 1000
            if not (has_int(hub_text, wait_s) and "CALIPER_NET_REPLY_WAIT_MS" in hub_text):
                problems.append(
                    f"{doc.rel}:{hub_sec.line_no}: Hub Forwarding must state {wait_s} seconds (`CALIPER_NET_REPLY_WAIT_MS`)"
                )
        if action_wait_ms is not None:
            wait_min = action_wait_ms // 60_000
            if not (has_int(hub_text, wait_min) and "CALIPER_NET_ACTION_WAIT_MS" in hub_text):
                problems.append(
                    f"{doc.rel}:{hub_sec.line_no}: Hub Forwarding must state {wait_min} minutes (`CALIPER_NET_ACTION_WAIT_MS`)"
                )

    if ctls_sec is not None:
        if ctls_keys.get("params") and max_params is not None:
            row = ctls_keys["params"]
            if not has_int(row.cells[2], max_params):
                problems.append(f"{doc.rel}:{row.line_no}: controls.params must state max {max_params}")
        if ctls_keys.get("actions") and max_actions is not None:
            row = ctls_keys["actions"]
            if not has_int(row.cells[2], max_actions):
                problems.append(f"{doc.rel}:{row.line_no}: controls.actions must state max {max_actions}")
        if len(ctls_sec.tables) < 4:
            problems.append(f"{doc.rel}:{ctls_sec.line_no}: controls section must have outer, run, param, and action tables")
        else:
            run_keys = _check_key_table(problems, doc.rel, "controls.run", ctls_sec.tables[1], src.py_run_keys)
            if run_keys.get("state"):
                row = run_keys["state"]
                for st in sorted(c_run_states):
                    if not has_token(row.cells[2], st):
                        problems.append(f"{doc.rel}:{row.line_no}: controls.run.state missing `{st}`")
            param_keys = _check_key_table(problems, doc.rel, "controls.params", ctls_sec.tables[2], src.py_param_keys)
            if param_keys.get("name") and name_max is not None:
                row = param_keys["name"]
                if not (has_int(row.cells[2], 1) and has_int(row.cells[2], name_max)):
                    problems.append(f"{doc.rel}:{row.line_no}: param.name must state 1 to {name_max} bytes")
            if param_keys.get("type"):
                row = param_keys["type"]
                for ptype in sorted(c_param_types):
                    if not has_token(row.cells[2], ptype):
                        problems.append(f"{doc.rel}:{row.line_no}: param.type missing `{ptype}`")
                if param_text_max is not None and not has_int(row.cells[2], param_text_max):
                    problems.append(f"{doc.rel}:{row.line_no}: param.type must state max {param_text_max:,} text bytes")
            if param_keys.get("choices") and max_choices is not None:
                row = param_keys["choices"]
                if not has_int(row.cells[2], max_choices):
                    problems.append(f"{doc.rel}:{row.line_no}: param.choices must state max {max_choices}")
            if param_keys.get("help") and text_max is not None:
                row = param_keys["help"]
                if not has_int(row.cells[2], text_max):
                    problems.append(f"{doc.rel}:{row.line_no}: param.help must state max {text_max:,} bytes")
            action_keys = _check_key_table(problems, doc.rel, "controls.actions", ctls_sec.tables[3], src.py_action_keys)
            if action_keys.get("name") and name_max is not None:
                row = action_keys["name"]
                if not (has_int(row.cells[2], 1) and has_int(row.cells[2], name_max)):
                    problems.append(f"{doc.rel}:{row.line_no}: action.name must state 1 to {name_max} bytes")
            if action_keys.get("help") and text_max is not None:
                row = action_keys["help"]
                if not has_int(row.cells[2], text_max):
                    problems.append(f"{doc.rel}:{row.line_no}: action.help must state max {text_max:,} bytes")

    if ctl_sec is not None:
        if ctl_keys.get("op"):
            row = ctl_keys["op"]
            for op in sorted(c_ops):
                if not has_token(row.cells[2], op):
                    problems.append(f"{doc.rel}:{row.line_no}: control.op missing `{op}`")
        if ctl_keys.get("intervene") and interp_max_bytes is not None:
            row = ctl_keys["intervene"]
            if not has_int(row.cells[2], interp_max_bytes):
                problems.append(f"{doc.rel}:{row.line_no}: control.intervene must state max {interp_max_bytes:,} bytes")
        if ctl_keys.get("interpretation") and interp_max_bytes is not None:
            row = ctl_keys["interpretation"]
            if not has_int(row.cells[2], interp_max_bytes):
                problems.append(
                    f"{doc.rel}:{row.line_no}: control.interpretation must state max {interp_max_bytes:,} bytes"
                )
        if ctl_rate is not None and not has_int(ctl_sec.full_text(), ctl_rate):
            problems.append(f"{doc.rel}:{ctl_sec.line_no}: control prose must state {ctl_rate} set requests per second")

    iv_sec = doc.find("Interventions")
    if iv_sec is None or not iv_sec.tables:
        problems.append(f"{doc.rel}:1: missing section or table `Interventions`")
    else:
        iv_keys = _check_key_table(problems, doc.rel, "Interventions", iv_sec.tables[0], {"points", "active"})
        iv_fields = src.py_iv_consts.get("FIELDS")
        iv_kinds = src.py_iv_consts.get("KINDS")
        ctl_iv_ops = src.py_ctl_types_consts.get("INTERVENE_OPS")
        if isinstance(iv_kinds, tuple) and isinstance(ctl_iv_ops, tuple) and iv_kinds != ctl_iv_ops:
            problems.append(
                f"{doc.rel}:{iv_sec.line_no}: built intervention ops drift between "
                f"{INTERVENTION_PY_REL} and {CONTROLS_TYPES_PY_REL}"
            )
        all_iv_ops = set(iv_fields.keys()) if isinstance(iv_fields, dict) else set()
        if not all_iv_ops:
            problems.append(f"{doc.rel}:{iv_sec.line_no}: cannot read FIELDS from {INTERVENTION_PY_REL}")
        if iv_keys.get("points"):
            row = iv_keys["points"]
            if max_points_listed is not None and not has_int(row.cells[2], max_points_listed):
                problems.append(f"{doc.rel}:{row.line_no}: interventions.points must state max {max_points_listed:,}")
            if point_max is not None and not has_int(row.cells[2], point_max):
                problems.append(f"{doc.rel}:{row.line_no}: interventions.points must state max {point_max} bytes")
        if iv_keys.get("active"):
            row = iv_keys["active"]
            if max_interventions is not None and not has_int(row.cells[2], max_interventions):
                problems.append(f"{doc.rel}:{row.line_no}: interventions.active must state max {max_interventions}")
            if interp_max_bytes is not None and not has_int(row.cells[2], interp_max_bytes):
                problems.append(
                    f"{doc.rel}:{row.line_no}: interventions.active must state max {interp_max_bytes:,} bytes"
                )
            for op in sorted(all_iv_ops):
                if not has_token(row.cells[2], op):
                    problems.append(f"{doc.rel}:{row.line_no}: interventions.active missing op `{op}`")
        iv_text = iv_sec.full_text()
        for op in sorted(all_iv_ops):
            if not has_token(iv_text, op):
                problems.append(f"{doc.rel}:{iv_sec.line_no}: Interventions prose missing op `{op}`")

    if rep_sec is not None:
        if rep_keys.get("status"):
            row = rep_keys["status"]
            for st in sorted(c_statuses):
                if not has_token(row.cells[2], st):
                    problems.append(f"{doc.rel}:{row.line_no}: control_reply.status missing `{st}`")
        if rep_keys.get("message") and text_max is not None:
            row = rep_keys["message"]
            if not has_int(row.cells[2], text_max):
                problems.append(f"{doc.rel}:{row.line_no}: control_reply.message must state max {text_max:,} bytes")
        if rep_keys.get("error") and text_max is not None:
            row = rep_keys["error"]
            if not has_int(row.cells[2], text_max):
                problems.append(f"{doc.rel}:{row.line_no}: control_reply.error must state max {text_max:,} bytes")
        if rep_keys.get("result") and interp_max_bytes is not None:
            row = rep_keys["result"]
            if not has_int(row.cells[2], interp_max_bytes):
                problems.append(
                    f"{doc.rel}:{row.line_no}: control_reply.result must state max {interp_max_bytes:,} bytes"
                )

    for code_name in ("intervene.op_reserved", "interpret.unsupported"):
        entry = src.codes.get(code_name)
        if not isinstance(entry, dict) or entry.get("status") != "active":
            problems.append(f"{doc.rel}:1: refusal code `{code_name}` is not active in {CODES_TOML_REL}")
        elif not has_token(full_doc_text, code_name):
            problems.append(f"{doc.rel}:1: refusal code `{code_name}` missing from page")


def check(root: pathlib.Path) -> list[str]:
    root = root.resolve()
    if not root.is_dir() or not (root / "docs" / "reference").is_dir():
        raise SourceError(f"{root} is not the repository root")
    for rel in REQUIRED_FILES:
        if not (root / rel).is_file():
            raise SourceError(f"missing required file {rel}")

    src = load_sources(root)
    problems: list[str] = []

    check_connection_page(parse_markdown(CONNECTION_DOC_REL, _read_text(root, CONNECTION_DOC_REL)), src, problems)
    check_data_page(parse_markdown(DATA_DOC_REL, _read_text(root, DATA_DOC_REL)), src, problems)
    check_data_view_page(parse_markdown(DATA_VIEW_DOC_REL, _read_text(root, DATA_VIEW_DOC_REL)), src, problems)
    check_selection_page(parse_markdown(SELECTION_DOC_REL, _read_text(root, SELECTION_DOC_REL)), src, problems)
    check_control_page(parse_markdown(CONTROL_DOC_REL, _read_text(root, CONTROL_DOC_REL)), src, problems)
    return problems


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--root",
        type=pathlib.Path,
        default=pathlib.Path(__file__).resolve().parents[2],
        help="repository root (default: parent of tools/)",
    )
    parser.add_argument(
        "--check",
        action="store_true",
        help="verify the five message reference pages (default mode)",
    )
    args = parser.parse_args(argv)
    try:
        problems = check(args.root)
    except SourceError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2
    for item in problems:
        print(item)
    if problems:
        print(f"{len(problems)} problem(s) in wire messages reference")
        return 1
    print("Wire messages reference verified: all five message pages match source declarations")
    return 0


if __name__ == "__main__":
    sys.exit(main())

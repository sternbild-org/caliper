#!/usr/bin/env python3
"""Generate and verify the wire frames reference from protocol sources.

Reads:
  - sdk/c/include/caliper/live_net.h
  - registry/limits.toml
  - sdk/python/caliper/_wire_frame.py
  - tests/support/fixtures/wire_v3/series.bin
  - tests/support/fixtures/wire_v3/invalid/expect.json
  - docs/reference/wire-frames.md

In --check mode (the default), verifies the generated worked example block
byte-for-byte and checks every bound constant, table row, close code, and
offset in docs/reference/wire-frames.md against the protocol sources.
In --write mode, regenerates the marked worked example block and runs all
bound checks.

Usage:
  generate_wire_frames_reference.py [--root <repo_root>] [--check | --write]
"""

from __future__ import annotations

import argparse
import ast
import dataclasses
import json
import pathlib
import re
import struct
import sys
import tomllib

DOC_REL = "docs/reference/wire-frames.md"
LIVE_NET_H_REL = "sdk/c/include/caliper/live_net.h"
LIMITS_TOML_REL = "registry/limits.toml"
WIRE_FRAME_PY_REL = "sdk/python/caliper/_wire_frame.py"
SERIES_BIN_REL = "tests/support/fixtures/wire_v3/series.bin"
INVALID_EXPECT_REL = "tests/support/fixtures/wire_v3/invalid/expect.json"

BEGIN_MARKER = "<!-- BEGIN generated wire frames example -->"
END_MARKER = "<!-- END generated wire frames example -->"

HEADER_STRUCT = struct.Struct("<IHHHHIIHH")

C_TYPE_INFO: dict[str, tuple[int, str]] = {
    "uint8_t": (1, "u8"),
    "uint16_t": (2, "u16"),
    "uint32_t": (4, "u32"),
    "uint64_t": (8, "u64"),
}

REQUIRED_DEFINES: tuple[str, ...] = (
    "CALIPER_NET_PROTOCOL_MAJOR",
    "CALIPER_NET_MAGIC",
    "CALIPER_NET_HEADER_BYTES",
    "CALIPER_NET_SECTION_ALIGN",
    "CALIPER_NET_FRAME_FLAGS_NONE",
    "CALIPER_NET_MAX_FRAME_BYTES",
    "CALIPER_NET_MAX_META_BYTES",
    "CALIPER_NET_MAX_SECTIONS",
    "CALIPER_NET_MAX_JSON_DEPTH",
    "CALIPER_NET_CLOSE_PROTOCOL_ERROR",
    "CALIPER_NET_CLOSE_UNSUPPORTED_MAJOR",
    "CALIPER_NET_CLOSE_TOO_BIG",
)

LIMIT_KEYS: dict[str, str] = {
    "CALIPER_NET_MAX_FRAME_BYTES": "wire_max_frame_bytes",
    "CALIPER_NET_MAX_META_BYTES": "wire_max_meta_bytes",
    "CALIPER_NET_MAX_SECTIONS": "wire_max_sections",
    "CALIPER_NET_MAX_JSON_DEPTH": "wire_max_json_depth",
}

EXPECTED_CLOSE_REASONS: dict[str, str] = {
    "truncated": "CALIPER_NET_CLOSE_PROTOCOL_ERROR",
    "bad_magic": "CALIPER_NET_CLOSE_PROTOCOL_ERROR",
    "malformed": "CALIPER_NET_CLOSE_PROTOCOL_ERROR",
    "unsupported_major": "CALIPER_NET_CLOSE_UNSUPPORTED_MAJOR",
    "too_big": "CALIPER_NET_CLOSE_TOO_BIG",
}

DESCRIPTOR_ORDER: tuple[str, ...] = ("name", "dtype", "shape", "encoding")


class SourceError(Exception):
    """Raised when a required source, marker, or root path is invalid."""


@dataclasses.dataclass(frozen=True)
class HeaderField:
    """One field of CaliperNetFrameHeader."""

    name: str
    offset: int
    size: int
    doc_type: str


@dataclasses.dataclass(frozen=True)
class LiveNetHeader:
    """Parsed framing constants, enums, and header layout from live_net.h."""

    defines: dict[str, int]
    header_fields: tuple[HeaderField, ...]
    message_types: dict[int, str]
    dtypes: dict[int, str]
    dtype_sizes: dict[int, int]
    encodings: dict[str, int]
    min_meta_bytes: int


@dataclasses.dataclass(frozen=True)
class PythonWireData:
    """Parsed dtype, encoding, and descriptor declarations from _wire_frame.py."""

    dtypes: dict[int, str]
    dtype_sizes: dict[int, int]
    np_dtypes: dict[int, str]
    from_np: frozenset[int]
    encodings: dict[str, int]
    descriptor_keys: frozenset[str]


@dataclasses.dataclass(frozen=True)
class DecodedSeriesExample:
    """Decoded contents of tests/support/fixtures/wire_v3/series.bin."""

    raw: bytes
    magic: int
    major: int
    minor: int
    msg_type: int
    flags: int
    frame_len: int
    meta_len: int
    section_count: int
    reserved: int
    section_lens: tuple[int, ...]
    meta_offset: int
    meta_end: int
    meta_bytes: bytes
    meta: dict[str, object]
    section0_offset: int
    section0_name: str
    section0_values: tuple[float, ...]


def _parse_c_int(expr: str) -> int | None:
    text = expr.strip()
    while text.startswith("(") and text.endswith(")"):
        inner = text[1:-1].strip()
        depth = 0
        balanced = True
        for ch in inner:
            if ch == "(":
                depth += 1
            elif ch == ")":
                depth -= 1
                if depth < 0:
                    balanced = False
                    break
        if balanced and depth == 0:
            text = inner
        else:
            break
    shift_match = re.fullmatch(
        r"(0[xX][0-9a-fA-F]+|\d+)[uUlL]*\s*<<\s*(\d+)[uUlL]*",
        text,
    )
    if shift_match:
        return int(shift_match.group(1), 0) << int(shift_match.group(2), 10)
    lit_match = re.fullmatch(r"(0[xX][0-9a-fA-F]+|\d+)[uUlL]*", text)
    if lit_match:
        return int(lit_match.group(1), 0)
    return None


def _extract_brace_body(code: str, open_pos: int) -> str | None:
    depth = 0
    for idx in range(open_pos, len(code)):
        ch = code[idx]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return code[open_pos + 1 : idx]
    return None


def parse_live_net_h(text: str) -> LiveNetHeader:
    """Parse framing macros, header struct, enums, and dtype sizes from live_net.h."""
    meta_min_match = re.search(
        r"meta_len\s+bytes\s+of\s+metadata:.*?at(?:\s|\*)+least\s+(\d+)\s+bytes",
        text,
        re.S,
    )
    if meta_min_match is None:
        meta_min_match = re.search(r"at(?:\s|\*)+least\s+(\d+)\s+bytes", text)
    if meta_min_match is None:
        raise SourceError(f"{LIVE_NET_H_REL}: missing metadata minimum byte rule")
    min_meta_bytes = int(meta_min_match.group(1))

    code = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    code = re.sub(r"//[^\n]*", "", code)

    defines: dict[str, int] = {}
    for line in code.splitlines():
        match = re.match(r"^\s*#define\s+(CALIPER_NET_[A-Z0-9_]+)\s+(.+?)\s*$", line)
        if not match:
            continue
        parsed_val = _parse_c_int(match.group(2))
        if parsed_val is not None:
            defines[match.group(1)] = parsed_val

    missing_defines = [name for name in REQUIRED_DEFINES if name not in defines]
    if missing_defines:
        raise SourceError(
            f"{LIVE_NET_H_REL}: missing required #define(s): {', '.join(missing_defines)}"
        )

    struct_match = re.search(
        r"typedef\s+struct\s+CaliperNetFrameHeader\s*\{(.*?)\}\s*CaliperNetFrameHeader\s*;",
        code,
        re.S,
    )
    if struct_match is None:
        raise SourceError(f"{LIVE_NET_H_REL}: missing CaliperNetFrameHeader struct")

    header_fields: list[HeaderField] = []
    offset = 0
    for line in struct_match.group(1).splitlines():
        field_match = re.match(r"^\s*(uint(?:8|16|32|64)_t)\s+([a-z_][a-z0-9_]*)\s*;", line)
        if not field_match:
            continue
        c_type, field_name = field_match.group(1), field_match.group(2)
        size, doc_type = C_TYPE_INFO[c_type]
        header_fields.append(HeaderField(field_name, offset, size, doc_type))
        offset += size
    if not header_fields:
        raise SourceError(f"{LIVE_NET_H_REL}: CaliperNetFrameHeader has no parsed fields")

    msg_enum = re.search(
        r"typedef\s+enum\s+CaliperNetMessageType\s*\{(.*?)\}\s*CaliperNetMessageType\s*;",
        code,
        re.S,
    )
    if msg_enum is None:
        raise SourceError(f"{LIVE_NET_H_REL}: missing CaliperNetMessageType enum")
    message_types: dict[int, str] = {}
    for name, raw_val in re.findall(
        r"CALIPER_NET_MSG_([A-Z0-9_]+)\s*=\s*(0[xX][0-9a-fA-F]+|\d+)",
        msg_enum.group(1),
    ):
        message_types[int(raw_val, 0)] = name.lower()
    for macro, val in defines.items():
        if macro.startswith("CALIPER_NET_MSG_"):
            message_types[val] = macro.removeprefix("CALIPER_NET_MSG_").lower()
    if not message_types:
        raise SourceError(f"{LIVE_NET_H_REL}: no message types parsed")

    dtype_enum = re.search(
        r"typedef\s+enum\s+CaliperNetDType\s*\{(.*?)\}\s*CaliperNetDType\s*;",
        code,
        re.S,
    )
    if dtype_enum is None:
        raise SourceError(f"{LIVE_NET_H_REL}: missing CaliperNetDType enum")
    dtypes: dict[int, str] = {}
    dtype_symbols: dict[str, int] = {}
    for name, raw_val in re.findall(r"CALIPER_NET_DTYPE_([A-Z0-9_]+)\s*=\s*(\d+)", dtype_enum.group(1)):
        dtype_id = int(raw_val)
        dtypes[dtype_id] = name.lower()
        dtype_symbols[f"CALIPER_NET_DTYPE_{name}"] = dtype_id
    for macro, val in defines.items():
        if macro.startswith("CALIPER_NET_DTYPE_"):
            dtypes[val] = macro.removeprefix("CALIPER_NET_DTYPE_").lower()
            dtype_symbols[macro] = val

    size_fn = re.search(r"caliper_net_dtype_size\s*\([^)]*\)\s*\{", code)
    if size_fn is None:
        raise SourceError(f"{LIVE_NET_H_REL}: missing caliper_net_dtype_size()")
    size_body = _extract_brace_body(code, size_fn.end() - 1)
    if size_body is None:
        raise SourceError(f"{LIVE_NET_H_REL}: unterminated caliper_net_dtype_size()")
    dtype_sizes: dict[int, int] = {}
    for case_tok, ret_val in re.findall(
        r"case\s+(CALIPER_NET_DTYPE_[A-Z0-9_]+|\d+)\s*:\s*return\s+(\d+)[uUlL]*\s*;",
        size_body,
    ):
        if case_tok.isdigit():
            dtype_id = int(case_tok)
        elif case_tok in dtype_symbols:
            dtype_id = dtype_symbols[case_tok]
        else:
            raise SourceError(f"{LIVE_NET_H_REL}: unknown dtype symbol in size switch: {case_tok}")
        dtype_sizes[dtype_id] = int(ret_val)
    if not dtypes or not dtype_sizes:
        raise SourceError(f"{LIVE_NET_H_REL}: missing dtype definitions or sizes")

    enc_enum = re.search(
        r"typedef\s+enum\s+CaliperNetEncoding\s*\{(.*?)\}\s*CaliperNetEncoding\s*;",
        code,
        re.S,
    )
    if enc_enum is None:
        raise SourceError(f"{LIVE_NET_H_REL}: missing CaliperNetEncoding enum")
    encodings: dict[str, int] = {}
    for name, raw_val in re.findall(r"CALIPER_NET_ENCODING_([A-Z0-9_]+)\s*=\s*(\d+)", enc_enum.group(1)):
        encodings[name.lower()] = int(raw_val)
    if "raw" not in encodings or "arrow_ipc" not in encodings:
        raise SourceError(f"{LIVE_NET_H_REL}: missing RAW or ARROW_IPC in CaliperNetEncoding")

    return LiveNetHeader(
        defines=defines,
        header_fields=tuple(header_fields),
        message_types=message_types,
        dtypes=dtypes,
        dtype_sizes=dtype_sizes,
        encodings=encodings,
        min_meta_bytes=min_meta_bytes,
    )


def parse_limits_toml(text: str) -> dict[str, int]:
    """Read framing bounds from registry/limits.toml."""
    try:
        data = tomllib.loads(text)
    except tomllib.TOMLDecodeError as exc:
        raise SourceError(f"{LIMITS_TOML_REL}: invalid TOML: {exc}") from None
    limit_table = data.get("limit")
    if not isinstance(limit_table, dict):
        raise SourceError(f"{LIMITS_TOML_REL}: missing [limit] table")
    values: dict[str, int] = {}
    for toml_key in LIMIT_KEYS.values():
        entry = limit_table.get(toml_key)
        if not isinstance(entry, dict) or type(entry.get("value")) is not int:
            raise SourceError(f"{LIMITS_TOML_REL}: missing integer limit.{toml_key}.value")
        values[toml_key] = entry["value"]
    return values


def _resolve_dtype_expr(node: ast.AST, members: dict[str, int]) -> int | None:
    if isinstance(node, ast.Attribute) and isinstance(node.value, ast.Name):
        if node.value.id == "DType" and node.attr in members:
            return members[node.attr]
    if isinstance(node, ast.Constant) and type(node.value) is int:
        return node.value
    return None


def parse_wire_frame_py(text: str) -> PythonWireData:
    """Parse DType, Encoding, numpy mappings, and Section.descriptor from _wire_frame.py."""
    try:
        tree = ast.parse(text, filename=WIRE_FRAME_PY_REL)
    except SyntaxError as exc:
        raise SourceError(f"{WIRE_FRAME_PY_REL}: invalid Python syntax: {exc}") from None

    dtype_members: dict[str, int] = {}
    dtypes: dict[int, str] = {}
    encodings: dict[str, int] = {}
    dtype_sizes: dict[int, int] = {}
    np_dtypes: dict[int, str] = {}
    from_np: set[int] = set()
    descriptor_keys: set[str] = set()

    for node in tree.body:
        if isinstance(node, ast.ClassDef) and node.name == "DType":
            for stmt in node.body:
                if (
                    isinstance(stmt, ast.Assign)
                    and len(stmt.targets) == 1
                    and isinstance(stmt.targets[0], ast.Name)
                    and isinstance(stmt.value, ast.Constant)
                    and type(stmt.value.value) is int
                ):
                    member = stmt.targets[0].id
                    dtype_id = stmt.value.value
                    dtype_members[member] = dtype_id
                    dtypes[dtype_id] = member.lower()
        elif isinstance(node, ast.ClassDef) and node.name == "Encoding":
            for stmt in node.body:
                if (
                    isinstance(stmt, ast.Assign)
                    and len(stmt.targets) == 1
                    and isinstance(stmt.targets[0], ast.Name)
                    and isinstance(stmt.value, ast.Constant)
                    and type(stmt.value.value) is int
                ):
                    encodings[stmt.targets[0].id.lower()] = stmt.value.value
        elif isinstance(node, ast.ClassDef) and node.name == "Section":
            for stmt in node.body:
                if isinstance(stmt, ast.FunctionDef) and stmt.name == "descriptor":
                    for sub in ast.walk(stmt):
                        if isinstance(sub, ast.Dict):
                            for key in sub.keys:
                                if isinstance(key, ast.Constant) and isinstance(key.value, str):
                                    descriptor_keys.add(key.value)
                        elif isinstance(sub, ast.Assign):
                            for target in sub.targets:
                                if (
                                    isinstance(target, ast.Subscript)
                                    and isinstance(target.slice, ast.Constant)
                                    and isinstance(target.slice.value, str)
                                ):
                                    descriptor_keys.add(target.slice.value)

    for node in tree.body:
        if not isinstance(node, ast.Assign) or len(node.targets) != 1:
            continue
        target = node.targets[0]
        if not isinstance(target, ast.Name) or not isinstance(node.value, ast.Dict):
            continue
        name = target.id
        if name == "DTYPE_SIZE":
            for key, val in zip(node.value.keys, node.value.values):
                if key is None:
                    continue
                dtype_id = _resolve_dtype_expr(key, dtype_members)
                if dtype_id is not None and isinstance(val, ast.Constant) and type(val.value) is int:
                    dtype_sizes[dtype_id] = val.value
        elif name == "_NP_DTYPE":
            for key, val in zip(node.value.keys, node.value.values):
                if key is None:
                    continue
                dtype_id = _resolve_dtype_expr(key, dtype_members)
                if dtype_id is not None and isinstance(val, ast.Constant) and isinstance(val.value, str):
                    np_dtypes[dtype_id] = val.value
        elif name == "_FROM_NP":
            for val in node.value.values:
                dtype_id = _resolve_dtype_expr(val, dtype_members)
                if dtype_id is not None:
                    from_np.add(dtype_id)
        elif name == "_DTYPE_NAME":
            for key, val in zip(node.value.keys, node.value.values):
                if key is None:
                    continue
                dtype_id = _resolve_dtype_expr(key, dtype_members)
                if dtype_id is not None and isinstance(val, ast.Constant) and isinstance(val.value, str):
                    dtypes[dtype_id] = val.value

    if not dtypes or not dtype_sizes or not np_dtypes or not encodings or not descriptor_keys:
        raise SourceError(
            f"{WIRE_FRAME_PY_REL}: missing DType, DTYPE_SIZE, _NP_DTYPE, Encoding, or Section.descriptor"
        )

    return PythonWireData(
        dtypes=dtypes,
        dtype_sizes=dtype_sizes,
        np_dtypes=np_dtypes,
        from_np=frozenset(from_np),
        encodings=encodings,
        descriptor_keys=frozenset(descriptor_keys),
    )


def parse_invalid_expect(text: str) -> dict[str, tuple[str, int]]:
    """Parse invalid frame expectations from tests/support/fixtures/wire_v3/invalid/expect.json."""
    try:
        data = json.loads(text)
    except ValueError as exc:
        raise SourceError(f"{INVALID_EXPECT_REL}: invalid JSON: {exc}") from None
    if not isinstance(data, dict) or not data:
        raise SourceError(f"{INVALID_EXPECT_REL}: expected a non-empty JSON object")
    out: dict[str, tuple[str, int]] = {}
    for filename, entry in data.items():
        if (
            not isinstance(filename, str)
            or not isinstance(entry, dict)
            or not isinstance(entry.get("reason"), str)
            or type(entry.get("close_code")) is not int
        ):
            raise SourceError(f"{INVALID_EXPECT_REL}: invalid expectation entry for {filename!r}")
        out[filename] = (entry["reason"], entry["close_code"])
    return out


def decode_series_example(raw: bytes, section_align: int) -> DecodedSeriesExample:
    """Decode tests/support/fixtures/wire_v3/series.bin into structured fields."""
    if section_align <= 0 or (section_align & (section_align - 1)) != 0:
        raise SourceError(f"section alignment must be a positive power of two, got {section_align}")
    if len(raw) < HEADER_STRUCT.size:
        raise SourceError(f"{SERIES_BIN_REL}: file has {len(raw)} bytes, fewer than {HEADER_STRUCT.size}")
    (
        magic,
        major,
        minor,
        msg_type,
        flags,
        frame_len,
        meta_len,
        section_count,
        reserved,
    ) = HEADER_STRUCT.unpack_from(raw, 0)
    if frame_len != len(raw):
        raise SourceError(f"{SERIES_BIN_REL}: frame_len {frame_len} disagrees with file size {len(raw)}")
    if section_count < 1:
        raise SourceError(f"{SERIES_BIN_REL}: expected at least 1 section, got {section_count}")
    meta_offset = HEADER_STRUCT.size + 4 * section_count
    if meta_offset > len(raw):
        raise SourceError(f"{SERIES_BIN_REL}: section table passes end of frame")
    section_lens = struct.unpack_from(f"<{section_count}I", raw, HEADER_STRUCT.size)
    meta_end = meta_offset + meta_len
    if meta_len < 2 or meta_end > len(raw):
        raise SourceError(f"{SERIES_BIN_REL}: invalid metadata bounds {meta_offset}..{meta_end}")
    meta_bytes = raw[meta_offset:meta_end]
    try:
        meta = json.loads(meta_bytes.decode("utf-8"))
    except (UnicodeDecodeError, ValueError) as exc:
        raise SourceError(f"{SERIES_BIN_REL}: invalid UTF-8 JSON metadata: {exc}") from None
    if not isinstance(meta, dict):
        raise SourceError(f"{SERIES_BIN_REL}: metadata is not a JSON object")
    sections_meta = meta.get("sections")
    if (
        not isinstance(sections_meta, list)
        or len(sections_meta) != section_count
        or not isinstance(sections_meta[0], dict)
        or not isinstance(sections_meta[0].get("name"), str)
    ):
        raise SourceError(f"{SERIES_BIN_REL}: missing valid section 0 descriptor in metadata")

    section0_offset = (meta_end + section_align - 1) & ~(section_align - 1)
    sec0_len = section_lens[0]
    if section0_offset + sec0_len > len(raw) or sec0_len % 4 != 0:
        raise SourceError(
            f"{SERIES_BIN_REL}: invalid float32 section 0 bounds {section0_offset} + {sec0_len}"
        )
    elem_count = sec0_len // 4
    section0_values = struct.unpack_from(f"<{elem_count}f", raw, section0_offset)

    return DecodedSeriesExample(
        raw=raw,
        magic=magic,
        major=major,
        minor=minor,
        msg_type=msg_type,
        flags=flags,
        frame_len=frame_len,
        meta_len=meta_len,
        section_count=section_count,
        reserved=reserved,
        section_lens=section_lens,
        meta_offset=meta_offset,
        meta_end=meta_end,
        meta_bytes=meta_bytes,
        meta=meta,
        section0_offset=section0_offset,
        section0_name=sections_meta[0]["name"],
        section0_values=section0_values,
    )


def _hex_bytes(data: bytes) -> str:
    return " ".join(f"{byte:02x}" for byte in data)


def _format_f32(value: float) -> str:
    return f"{value:g}"


def render_example_block(example: DecodedSeriesExample, live_net: LiveNetHeader) -> str:
    """Render the worked example hex dump, breakdown table, and canonical JSON."""
    lines = ["```text"]
    for offset in range(0, len(example.raw), 16):
        chunk = example.raw[offset : offset + 16]
        lines.append(f"{offset:04x}  {_hex_bytes(chunk)}")
    lines.append("```")
    lines.append("")

    magic_raw = example.raw[0:4]
    if all(32 <= byte < 127 for byte in magic_raw):
        magic_text = magic_raw.decode("ascii")
    else:
        magic_text = f"0x{example.magic:08X}"
    msg_name = live_net.message_types.get(example.msg_type, "unknown")

    lines.extend(
        [
            "| Offset | Bytes | Field | Value |",
            "|---|---|---|---|",
            f"| 0 | `{_hex_bytes(magic_raw)}` | `magic` | `{magic_text}` |",
            f"| 4 | `{_hex_bytes(example.raw[4:6])}` | `major` | {example.major} |",
            f"| 6 | `{_hex_bytes(example.raw[6:8])}` | `minor` | {example.minor} |",
            f"| 8 | `{_hex_bytes(example.raw[8:10])}` | `type` | `0x{example.msg_type:04x}`, {msg_name} |",
            f"| 10 | `{_hex_bytes(example.raw[10:12])}` | `flags` | {example.flags} |",
            f"| 12 | `{_hex_bytes(example.raw[12:16])}` | `frame_len` | {example.frame_len} |",
            f"| 16 | `{_hex_bytes(example.raw[16:20])}` | `meta_len` | {example.meta_len} |",
            f"| 20 | `{_hex_bytes(example.raw[20:22])}` | `section_count` | {example.section_count} |",
            f"| 22 | `{_hex_bytes(example.raw[22:24])}` | `reserved` | {example.reserved} |",
        ]
    )

    for idx, sec_len in enumerate(example.section_lens):
        off = HEADER_STRUCT.size + 4 * idx
        lines.append(
            f"| {off} | `{_hex_bytes(example.raw[off : off + 4])}` | `section_len[{idx}]` | {sec_len} |"
        )

    lines.append(
        f"| {example.meta_offset} | `{_hex_bytes(example.meta_bytes[:2])}` to `{_hex_bytes(example.meta_bytes[-2:])}`"
        f" | metadata | {example.meta_len} bytes, ending at offset {example.meta_end} |"
    )

    if example.section0_offset > example.meta_end:
        pad_raw = example.raw[example.meta_end : example.section0_offset]
        align = live_net.defines["CALIPER_NET_SECTION_ALIGN"]
        lines.append(
            f"| {example.meta_end} | `{_hex_bytes(pad_raw)}` | padding"
            f" | up to {example.section0_offset}, the next multiple of {align} |"
        )

    for idx, val in enumerate(example.section0_values):
        off = example.section0_offset + 4 * idx
        lines.append(
            f"| {off} | `{_hex_bytes(example.raw[off : off + 4])}`"
            f" | `{example.section0_name}[{idx}]` | {_format_f32(val)} |"
        )

    canonical_json = json.dumps(
        example.meta,
        separators=(",", ":"),
        sort_keys=True,
        ensure_ascii=False,
        allow_nan=False,
    )
    lines.extend(
        [
            "",
            "The metadata, in canonical form:",
            "",
            "```json",
            canonical_json,
            "```",
        ]
    )
    return "\n".join(lines) + "\n"


def replace_marked_block(existing: str, begin: str, end: str, body: str, rel: str) -> str:
    """Replace the text between begin + '\\n' and end in a Markdown page."""
    begin_count = existing.count(begin)
    end_count = existing.count(end)
    if begin_count == 0 or end_count == 0:
        raise SourceError(f"{rel}: missing markers {begin!r} ... {end!r}")
    if begin_count > 1 or end_count > 1:
        raise SourceError(f"{rel}: duplicated markers {begin!r} ... {end!r}")

    begin_idx = existing.index(begin)
    end_idx = existing.index(end)
    if end_idx < begin_idx:
        raise SourceError(f"{rel}: markers out of order {begin!r} ... {end!r}")

    after_begin = begin_idx + len(begin)
    if after_begin >= len(existing) or existing[after_begin] != "\n" or end_idx < after_begin + 1:
        raise SourceError(f"{rel}: requires a newline after {begin!r} before {end!r}")
    if end_idx > 0 and existing[end_idx - 1] != "\n":
        raise SourceError(f"{rel}: requires a newline before {end!r}")

    return existing[: after_begin + 1] + body + existing[end_idx:]


def split_sections(doc_text: str) -> dict[str, str]:
    """Map each Markdown heading title to its section body text."""
    sections: dict[str, list[str]] = {}
    current: str | None = None
    fence: str | None = None
    for line in doc_text.splitlines():
        fence_match = re.match(r"^\s*(`{3,}|~{3,})", line)
        if fence_match:
            marker = fence_match.group(1)[0]
            if fence is None:
                fence = marker
            elif line.lstrip().startswith(fence * 3):
                fence = None
            if current is not None:
                sections[current].append(line)
            continue
        if fence is None:
            heading = re.match(r"^#{1,6}\s+(.+?)\s*$", line)
            if heading:
                current = heading.group(1)
                sections[current] = []
                continue
        if current is not None:
            sections[current].append(line)
    return {title: "\n".join(body) for title, body in sections.items()}


def extract_markdown_tables(section_text: str) -> list[tuple[list[str], list[list[str]]]]:
    """Extract all pipe tables outside fenced code blocks in a section."""
    lines = section_text.splitlines()
    tables: list[tuple[list[str], list[list[str]]]] = []
    fence: str | None = None
    idx = 0
    while idx < len(lines):
        line = lines[idx]
        fence_match = re.match(r"^\s*(`{3,}|~{3,})", line)
        if fence_match:
            marker = fence_match.group(1)[0]
            if fence is None:
                fence = marker
            elif line.lstrip().startswith(fence * 3):
                fence = None
            idx += 1
            continue
        if (
            fence is None
            and line.startswith("|")
            and idx + 1 < len(lines)
            and re.fullmatch(r"\|(?:\s*:?-+:?\s*\|)+\s*", lines[idx + 1])
        ):
            headers = [cell.strip() for cell in line.strip().strip("|").split("|")]
            idx += 2
            rows: list[list[str]] = []
            while idx < len(lines) and lines[idx].startswith("|"):
                rows.append([cell.strip() for cell in lines[idx].strip().strip("|").split("|")])
                idx += 1
            tables.append((headers, rows))
            continue
        idx += 1
    return tables


def check_bound_facts(
    doc_text: str,
    live_net: LiveNetHeader,
    limits: dict[str, int],
    py_wire: PythonWireData,
    invalid_expect: dict[str, tuple[str, int]],
    example: DecodedSeriesExample,
) -> list[str]:
    """Validate all bound tables, limits, close codes, and worked example prose."""
    problems: list[str] = []

    header_bytes = live_net.defines["CALIPER_NET_HEADER_BYTES"]
    struct_total = sum(field.size for field in live_net.header_fields)
    if struct_total != header_bytes:
        problems.append(
            f"{LIVE_NET_H_REL}: CaliperNetFrameHeader size {struct_total}"
            f" disagrees with CALIPER_NET_HEADER_BYTES ({header_bytes})"
        )

    for c_macro, toml_key in LIMIT_KEYS.items():
        if live_net.defines[c_macro] != limits[toml_key]:
            problems.append(
                f"{LIVE_NET_H_REL}: {c_macro} ({live_net.defines[c_macro]})"
                f" disagrees with {LIMITS_TOML_REL} limit.{toml_key} ({limits[toml_key]})"
            )

    if live_net.dtypes != py_wire.dtypes:
        problems.append(
            f"{LIVE_NET_H_REL}: dtype ids/names {live_net.dtypes}"
            f" disagree with {WIRE_FRAME_PY_REL} {py_wire.dtypes}"
        )
    if live_net.dtype_sizes != py_wire.dtype_sizes:
        problems.append(
            f"{LIVE_NET_H_REL}: dtype sizes {live_net.dtype_sizes}"
            f" disagree with {WIRE_FRAME_PY_REL} {py_wire.dtype_sizes}"
        )
    if live_net.encodings != py_wire.encodings:
        problems.append(
            f"{LIVE_NET_H_REL}: encodings {live_net.encodings}"
            f" disagree with {WIRE_FRAME_PY_REL} {py_wire.encodings}"
        )

    seen_close_macros: set[str] = set()
    for fname, (reason, code) in sorted(invalid_expect.items()):
        macro = EXPECTED_CLOSE_REASONS.get(reason)
        if macro is None:
            continue
        seen_close_macros.add(macro)
        expected_code = live_net.defines[macro]
        if code != expected_code:
            problems.append(
                f"{INVALID_EXPECT_REL}: {fname} close_code {code}"
                f" disagrees with {macro} ({expected_code})"
            )
    for macro in sorted(set(EXPECTED_CLOSE_REASONS.values()) - seen_close_macros):
        problems.append(f"{INVALID_EXPECT_REL}: no fixture covers {macro}")

    magic = live_net.defines["CALIPER_NET_MAGIC"]
    major = live_net.defines["CALIPER_NET_PROTOCOL_MAJOR"]
    flags_none = live_net.defines["CALIPER_NET_FRAME_FLAGS_NONE"]
    max_sections = live_net.defines["CALIPER_NET_MAX_SECTIONS"]
    section_align = live_net.defines["CALIPER_NET_SECTION_ALIGN"]
    max_json_depth = live_net.defines["CALIPER_NET_MAX_JSON_DEPTH"]
    max_frame_bytes = live_net.defines["CALIPER_NET_MAX_FRAME_BYTES"]
    max_meta_bytes = live_net.defines["CALIPER_NET_MAX_META_BYTES"]
    close_proto = live_net.defines["CALIPER_NET_CLOSE_PROTOCOL_ERROR"]
    close_major = live_net.defines["CALIPER_NET_CLOSE_UNSUPPORTED_MAJOR"]
    close_too_big = live_net.defines["CALIPER_NET_CLOSE_TOO_BIG"]

    if example.magic != magic:
        problems.append(
            f"{SERIES_BIN_REL}: magic 0x{example.magic:08X} disagrees with CALIPER_NET_MAGIC (0x{magic:08X})"
        )
    if example.major != major:
        problems.append(
            f"{SERIES_BIN_REL}: major {example.major} disagrees with CALIPER_NET_PROTOCOL_MAJOR ({major})"
        )
    if example.msg_type not in live_net.message_types:
        problems.append(f"{SERIES_BIN_REL}: unknown message type 0x{example.msg_type:04X}")

    sections = split_sections(doc_text)

    # Frame Layout table and section alignment rule.
    frame_layout = sections.get("Frame Layout")
    if frame_layout is None:
        problems.append(f"{DOC_REL}: missing 'Frame Layout' section")
    else:
        layout_tables = extract_markdown_tables(frame_layout)
        if not layout_tables or layout_tables[0][0] != ["Offset", "Size", "Type", "Field", "Rule"]:
            problems.append(f"{DOC_REL}: missing Frame Layout table with expected columns")
        else:
            rows = layout_tables[0][1]
            if len(rows) < len(live_net.header_fields) + 2:
                problems.append(f"{DOC_REL}: Frame Layout table has too few rows")
            else:
                for idx, hfield in enumerate(live_net.header_fields):
                    row = rows[idx]
                    expected_prefix = [
                        str(hfield.offset),
                        str(hfield.size),
                        hfield.doc_type,
                        f"`{hfield.name}`",
                    ]
                    if row[:4] != expected_prefix:
                        problems.append(
                            f"{DOC_REL}: Frame Layout row {idx + 1} has {row[:4]}, expected {expected_prefix}"
                        )
                by_field = {row[3]: row for row in rows if len(row) >= 5}

                magic_hex = f"`0x{magic:08X}`"
                magic_chars = " ".join(chr(byte) for byte in struct.pack("<I", magic))
                magic_rule = by_field.get("`magic`", ["", "", "", "", ""])[4]
                if magic_hex not in magic_rule or f"`{magic_chars}`" not in magic_rule:
                    problems.append(
                        f"{DOC_REL}: Frame Layout magic rule does not match {magic_hex} / `{magic_chars}`"
                    )

                major_rule = by_field.get("`major`", ["", "", "", "", ""])[4]
                if major_rule != str(major):
                    problems.append(
                        f"{DOC_REL}: Frame Layout major rule is {major_rule!r}, expected {str(major)!r}"
                    )

                flags_rule = by_field.get("`flags`", ["", "", "", "", ""])[4]
                if not re.search(rf"\bwrite\s+{flags_none}\b", flags_rule):
                    problems.append(
                        f"{DOC_REL}: Frame Layout flags rule does not specify default value {flags_none}"
                    )

                sec_count_rule = by_field.get("`section_count`", ["", "", "", "", ""])[4]
                if f"0 to {max_sections}" not in sec_count_rule:
                    problems.append(
                        f"{DOC_REL}: Frame Layout section_count rule does not state '0 to {max_sections}'"
                    )

                sec_len_row = by_field.get("`section_len[i]`")
                if sec_len_row is None or sec_len_row[0] != str(header_bytes):
                    problems.append(
                        f"{DOC_REL}: Frame Layout section_len[i] offset does not equal {header_bytes}"
                    )

                meta_row = by_field.get("metadata")
                if meta_row is None or not meta_row[0].startswith(f"{header_bytes} + "):
                    problems.append(
                        f"{DOC_REL}: Frame Layout metadata offset does not start at '{header_bytes} + '"
                    )

        if f"multiple of {section_align}" not in frame_layout:
            problems.append(
                f"{DOC_REL}: Frame Layout prose does not state alignment 'multiple of {section_align}'"
            )

    # Metadata rules.
    metadata_section = sections.get("Metadata")
    if metadata_section is None:
        problems.append(f"{DOC_REL}: missing 'Metadata' section")
    else:
        if f"at least {live_net.min_meta_bytes} bytes" not in metadata_section:
            problems.append(
                f"{DOC_REL}: Metadata prose does not state 'at least {live_net.min_meta_bytes} bytes'"
            )
        if f"at most {max_json_depth} deep" not in metadata_section:
            problems.append(
                f"{DOC_REL}: Metadata prose does not state 'at most {max_json_depth} deep'"
            )

    # Sections descriptor keys and Dtype table.
    sections_sec = sections.get("Sections")
    if sections_sec is None:
        problems.append(f"{DOC_REL}: missing 'Sections' section")
    else:
        sec_tables = extract_markdown_tables(sections_sec)
        if len(sec_tables) < 2:
            problems.append(f"{DOC_REL}: Sections requires descriptor and dtype tables")
        else:
            desc_headers, desc_rows = sec_tables[0]
            if desc_headers != ["Key", "Type", "Meaning"]:
                problems.append(f"{DOC_REL}: Sections descriptor table has unexpected columns {desc_headers}")
            else:
                doc_keys = tuple(row[0].strip("`") for row in desc_rows if row)
                if set(doc_keys) != py_wire.descriptor_keys or doc_keys != DESCRIPTOR_ORDER:
                    problems.append(
                        f"{DOC_REL}: Sections descriptor keys {doc_keys} disagree with {DESCRIPTOR_ORDER}"
                    )
                desc_by_key = {row[0].strip("`"): row for row in desc_rows if len(row) >= 3}
                enc_meaning = desc_by_key.get("encoding", ["", "", ""])[2]
                enc_raw = live_net.encodings["raw"]
                enc_arrow = live_net.encodings["arrow_ipc"]
                if f"{enc_raw}, a raw array" not in enc_meaning or f"{enc_arrow}, Arrow IPC" not in enc_meaning:
                    problems.append(
                        f"{DOC_REL}: Sections encoding row does not match raw={enc_raw}, arrow_ipc={enc_arrow}"
                    )

            dtype_headers, dtype_rows = sec_tables[1]
            if dtype_headers != ["Id", "Name", "Item size", "numpy", "TypedArray"]:
                problems.append(f"{DOC_REL}: Sections dtype table has unexpected columns {dtype_headers}")
            else:
                expected_ids = sorted(live_net.dtypes)
                if len(dtype_rows) != len(expected_ids):
                    problems.append(
                        f"{DOC_REL}: Sections dtype table has {len(dtype_rows)} rows, expected {len(expected_ids)}"
                    )
                else:
                    for row, dtype_id in zip(dtype_rows, expected_ids):
                        expected_np = (
                            f"`{py_wire.np_dtypes[dtype_id]}`"
                            if dtype_id in py_wire.from_np and dtype_id in py_wire.np_dtypes
                            else "none"
                        )
                        expected_cols = [
                            str(dtype_id),
                            f"`{live_net.dtypes[dtype_id]}`",
                            str(live_net.dtype_sizes[dtype_id]),
                            expected_np,
                        ]
                        if row[:4] != expected_cols:
                            problems.append(
                                f"{DOC_REL}: dtype row {dtype_id} has {row[:4]}, expected {expected_cols}"
                            )

    # Frame Decoding table.
    decoding_sec = sections.get("Frame Decoding")
    if decoding_sec is None:
        problems.append(f"{DOC_REL}: missing 'Frame Decoding' section")
    else:
        dec_tables = extract_markdown_tables(decoding_sec)
        if not dec_tables or dec_tables[0][0] != ["Step", "Check", "Close code"]:
            problems.append(f"{DOC_REL}: missing Frame Decoding table with expected columns")
        else:
            steps = {row[0]: (row[1], row[2]) for row in dec_tables[0][1] if len(row) >= 3}
            required_steps = [str(num) for num in range(1, 10)]
            missing_steps = [step for step in required_steps if step not in steps]
            if missing_steps:
                problems.append(f"{DOC_REL}: Frame Decoding table missing step(s): {', '.join(missing_steps)}")
            else:
                for step_num in ("1", "2", "4", "6", "7", "8", "9"):
                    if steps[step_num][1] != str(close_proto):
                        problems.append(
                            f"{DOC_REL}: Frame Decoding step {step_num} close code is"
                            f" {steps[step_num][1]!r}, expected {str(close_proto)!r}"
                        )
                if f"`0x{magic:08X}`" not in steps["2"][0]:
                    problems.append(
                        f"{DOC_REL}: Frame Decoding step 2 does not cite magic `0x{magic:08X}`"
                    )
                if f"is not {major}" not in steps["3"][0] or steps["3"][1] != str(close_major):
                    problems.append(
                        f"{DOC_REL}: Frame Decoding step 3 does not match major {major} / close code {close_major}"
                    )
                if f"{header_bytes} bytes" not in steps["4"][0]:
                    problems.append(
                        f"{DOC_REL}: Frame Decoding step 4 does not cite {header_bytes} bytes"
                    )
                if max_frame_bytes % (1 << 20) != 0 or max_meta_bytes % (1 << 20) != 0:
                    problems.append(
                        f"{LIVE_NET_H_REL}: frame or metadata cap is not a whole MiB multiple"
                    )
                else:
                    frame_mib = max_frame_bytes >> 20
                    meta_mib = max_meta_bytes >> 20
                    step5_text, step5_code = steps["5"]
                    if (
                        f"`frame_len` over {frame_mib} MiB" not in step5_text
                        or f"`meta_len` over {meta_mib} MiB" not in step5_text
                        or f"`section_count` over {max_sections}" not in step5_text
                        or step5_code != str(close_too_big)
                    ):
                        problems.append(
                            f"{DOC_REL}: Frame Decoding step 5 does not match"
                            f" {frame_mib} MiB / {meta_mib} MiB / {max_sections} / close code {close_too_big}"
                        )

    # Worked Example trailing Float32Array prose.
    worked_sec = sections.get("Worked Example")
    if worked_sec is None:
        problems.append(f"{DOC_REL}: missing 'Worked Example' section")
    else:
        _, _, trailing = worked_sec.partition(END_MARKER)
        expected_offset = example.section0_offset
        expected_count = len(example.section0_values)
        expected_call = f"`new Float32Array(buffer, {expected_offset}, {expected_count})`"
        if f"offset {expected_offset}" not in trailing or expected_call not in trailing:
            problems.append(
                f"{DOC_REL}: Worked Example trailing prose does not match"
                f" offset {expected_offset} and {expected_call}"
            )

    return problems


def run(root: pathlib.Path, write: bool) -> tuple[int, list[str], str]:
    """Verify or update docs/reference/wire-frames.md under root."""
    if not root.is_dir():
        raise SourceError(f"{root}: repository root does not exist")

    required_paths = (
        DOC_REL,
        LIVE_NET_H_REL,
        LIMITS_TOML_REL,
        WIRE_FRAME_PY_REL,
        SERIES_BIN_REL,
        INVALID_EXPECT_REL,
    )
    for rel in required_paths:
        if not (root / rel).is_file():
            raise SourceError(f"{rel}: required file does not exist")

    live_net = parse_live_net_h((root / LIVE_NET_H_REL).read_text(encoding="utf-8"))
    limits = parse_limits_toml((root / LIMITS_TOML_REL).read_text(encoding="utf-8"))
    py_wire = parse_wire_frame_py((root / WIRE_FRAME_PY_REL).read_text(encoding="utf-8"))
    invalid_expect = parse_invalid_expect((root / INVALID_EXPECT_REL).read_text(encoding="utf-8"))
    example = decode_series_example(
        (root / SERIES_BIN_REL).read_bytes(),
        live_net.defines["CALIPER_NET_SECTION_ALIGN"],
    )

    doc_path = root / DOC_REL
    existing = doc_path.read_text(encoding="utf-8")
    rendered_block = render_example_block(example, live_net)
    updated_doc = replace_marked_block(existing, BEGIN_MARKER, END_MARKER, rendered_block, DOC_REL)

    problems = check_bound_facts(updated_doc, live_net, limits, py_wire, invalid_expect, example)
    if write:
        if problems:
            return 1, problems, updated_doc
        if updated_doc != existing:
            doc_path.write_text(updated_doc, encoding="utf-8", newline="\n")
            return 0, [], f"Wrote {DOC_REL}"
        return 0, [], f"{DOC_REL} is already up to date"

    if updated_doc != existing:
        problems.insert(
            0,
            f"{DOC_REL}: generated worked example block is out of date"
            " (run tools/docs/generate_wire_frames_reference.py --write)",
        )
    if problems:
        return 1, problems, updated_doc
    return 0, [], f"{DOC_REL} is complete and up to date"


def main(argv: list[str] | None = None) -> int:
    """CLI entry point for checking or regenerating docs/reference/wire-frames.md."""
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--root",
        type=pathlib.Path,
        default=pathlib.Path(__file__).resolve().parents[2],
        help="repository root (default: parent of tools/)",
    )
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true", help="verify docs/reference/wire-frames.md")
    mode.add_argument("--write", action="store_true", help="regenerate the worked example block")
    args = parser.parse_args(argv)

    try:
        code, problems, message = run(args.root.resolve(), write=args.write)
    except SourceError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2

    if code != 0:
        for problem in problems:
            print(problem)
        print(f"{len(problems)} problem(s) in wire frames reference")
        return code
    print(message)
    return 0


if __name__ == "__main__":
    sys.exit(main())

"""Unit tests for tools/docs/generate_wire_frames_reference.py."""

from __future__ import annotations

import contextlib
import io
import json
import pathlib
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]
TOOLS_DOCS = ROOT / "tools" / "docs"
if str(TOOLS_DOCS) not in sys.path:
    sys.path.insert(0, str(TOOLS_DOCS))

import generate_wire_frames_reference as gen_wire_frames  # noqa: E402

SYNTHETIC_LIVE_NET_H = """\
/*
 * FRAMES
 *   3. meta_len bytes of metadata: one UTF-8 JSON object (RFC 8259), at
 *      least 2 bytes, no byte order mark, nesting depth at most
 *      CALIPER_NET_MAX_JSON_DEPTH;
 */
#define CALIPER_NET_PROTOCOL_MAJOR 3u
#define CALIPER_NET_MAGIC          0x574c4143u
#define CALIPER_NET_HEADER_BYTES   24u
#define CALIPER_NET_SECTION_ALIGN  8u
#define CALIPER_NET_FRAME_FLAGS_NONE 0x0000u

typedef struct CaliperNetFrameHeader {
    uint32_t magic;
    uint16_t major;
    uint16_t minor;
    uint16_t type;
    uint16_t flags;
    uint32_t frame_len;
    uint32_t meta_len;
    uint16_t section_count;
    uint16_t reserved;
} CaliperNetFrameHeader;

typedef enum CaliperNetMessageType {
    CALIPER_NET_MSG_HELLO  = 0x0001,
    CALIPER_NET_MSG_SERIES = 0x0031
} CaliperNetMessageType;

typedef enum CaliperNetDType {
    CALIPER_NET_DTYPE_F32  = 0,
    CALIPER_NET_DTYPE_F16  = 1,
    CALIPER_NET_DTYPE_BF16 = 2,
    CALIPER_NET_DTYPE_I64  = 3,
    CALIPER_NET_DTYPE_I32  = 4,
    CALIPER_NET_DTYPE_U8   = 5
} CaliperNetDType;

typedef enum CaliperNetEncoding {
    CALIPER_NET_ENCODING_RAW       = 0,
    CALIPER_NET_ENCODING_ARROW_IPC = 1
} CaliperNetEncoding;

#define CALIPER_NET_CLOSE_TOO_BIG           1009
#define CALIPER_NET_CLOSE_PROTOCOL_ERROR    4000
#define CALIPER_NET_CLOSE_UNSUPPORTED_MAJOR 4001

#define CALIPER_NET_MAX_FRAME_BYTES     (64u << 20)
#define CALIPER_NET_MAX_META_BYTES      (1u << 20)
#define CALIPER_NET_MAX_SECTIONS        8u
#define CALIPER_NET_MAX_JSON_DEPTH      16u

static inline uint32_t caliper_net_dtype_size(int32_t dtype) {
    switch (dtype) {
        case CALIPER_NET_DTYPE_F32:  return 4u;
        case CALIPER_NET_DTYPE_F16:  return 2u;
        case CALIPER_NET_DTYPE_BF16: return 2u;
        case CALIPER_NET_DTYPE_I64:  return 8u;
        case CALIPER_NET_DTYPE_I32:  return 4u;
        case CALIPER_NET_DTYPE_U8:   return 1u;
        case 6:                      return 2u;
        default:                     return 0u;
    }
}

#define CALIPER_NET_DTYPE_U16 6
"""

SYNTHETIC_LIMITS_TOML = """\
schema_version = 1

[limit.wire_max_frame_bytes]
value = 67108864

[limit.wire_max_meta_bytes]
value = 1048576

[limit.wire_max_sections]
value = 8

[limit.wire_max_json_depth]
value = 16
"""

SYNTHETIC_WIRE_FRAME_PY = """\
import enum


class DType(enum.IntEnum):
    F32 = 0
    F16 = 1
    BF16 = 2
    I64 = 3
    I32 = 4
    U8 = 5
    U16 = 6


class Encoding(enum.IntEnum):
    RAW = 0
    ARROW_IPC = 1


DTYPE_SIZE = {
    DType.F32: 4,
    DType.F16: 2,
    DType.BF16: 2,
    DType.I64: 8,
    DType.I32: 4,
    DType.U8: 1,
    DType.U16: 2,
}
_NP_DTYPE = {
    DType.F32: "<f4",
    DType.F16: "<f2",
    DType.BF16: "<u2",
    DType.I64: "<i8",
    DType.I32: "<i4",
    DType.U8: "u1",
    DType.U16: "<u2",
}
_FROM_NP = {
    "float32": DType.F32,
    "float16": DType.F16,
    "int64": DType.I64,
    "int32": DType.I32,
    "uint8": DType.U8,
    "uint16": DType.U16,
}
_DTYPE_NAME = {
    DType.F32: "f32",
    DType.F16: "f16",
    DType.BF16: "bf16",
    DType.I64: "i64",
    DType.I32: "i32",
    DType.U8: "u8",
    DType.U16: "u16",
}


class Section:
    def descriptor(self) -> dict:
        d = {"name": "values", "dtype": 0, "shape": [3]}
        d["encoding"] = 0
        return d
"""

SYNTHETIC_INVALID_EXPECT = {
    "bad_magic.bin": {"close_code": 4000, "reason": "bad_magic"},
    "frame_too_big.bin": {"close_code": 1009, "reason": "too_big"},
    "major_4.bin": {"close_code": 4001, "reason": "unsupported_major"},
    "short.bin": {"close_code": 4000, "reason": "truncated"},
    "meta_not_json.bin": {"close_code": 4000, "reason": "malformed"},
}

SYNTHETIC_WIRE_FRAMES_MD = """\
---
kind: reference
---

# Wire Frames

## Frames

### Frame Layout

| Offset | Size | Type | Field | Rule |
|---|---|---|---|---|
| 0 | 4 | u32 | `magic` | `0x574C4143`, the bytes `C A L W` |
| 4 | 2 | u16 | `major` | 3 |
| 6 | 2 | u16 | `minor` | Minor version |
| 8 | 2 | u16 | `type` | Message type |
| 10 | 2 | u16 | `flags` | Frame flags, senders write 0 |
| 12 | 4 | u32 | `frame_len` | Bytes of the whole frame |
| 16 | 4 | u32 | `meta_len` | Bytes of the metadata |
| 20 | 2 | u16 | `section_count` | Payload sections, 0 to 8 |
| 22 | 2 | u16 | `reserved` | 0 when sent |
| 24 | 4 × `section_count` | u32 each | `section_len[i]` | Bytes of section i |
| 24 + 4 × `section_count` | `meta_len` | UTF-8 | metadata | One JSON object |
| See below | `section_len[i]` | bytes | section i | A raw array |

Section i starts at the first offset that is a multiple of 8.

### Metadata

The metadata is one JSON object in UTF-8. It is at least 2 bytes long and nests objects and arrays at most 16 deep.

### Sections

| Key | Type | Meaning |
|---|---|---|
| `name` | string | Unique section name |
| `dtype` | integer | Dtype id |
| `shape` | array of integers | Row-major shape |
| `encoding` | integer, optional | 0, a raw array (the default). 1, Arrow IPC, is reserved and not used in version 3 |

| Id | Name | Item size | numpy | TypedArray |
|---|---|---|---|---|
| 0 | `f32` | 4 | `<f4` | `Float32Array` |
| 1 | `f16` | 2 | `<f2` | `Float16Array` where available |
| 2 | `bf16` | 2 | none | `Uint16Array` (raw bits) |
| 3 | `i64` | 8 | `<i8` | `BigInt64Array` |
| 4 | `i32` | 4 | `<i4` | `Int32Array` |
| 5 | `u8` | 1 | `u1` | `Uint8Array` |
| 6 | `u16` | 2 | `<u2` | `Uint16Array` |

### Frame Decoding

| Step | Check | Close code |
|---|---|---|
| 1 | Fewer than 8 bytes | 4000 |
| 2 | `magic` is not `0x574C4143` | 4000 |
| 3 | `major` is not 3 | 4001 |
| 4 | Fewer than 24 bytes | 4000 |
| 5 | `frame_len` over 64 MiB, `meta_len` over 1 MiB, or `section_count` over 8 | 1009 |
| 6 | The message length is not `frame_len` | 4000 |
| 7 | The layout does not end exactly at `frame_len` | 4000 |
| 8 | The metadata is not a JSON object | 4000 |
| 9 | `sections` is invalid | 4000 |

## Worked Example

<!-- BEGIN generated wire frames example -->
<!-- END generated wire frames example -->

The values section starts at offset 152, so a browser reads it as `new Float32Array(buffer, 152, 3)`.
"""


def _build_series_bin(
    values: tuple[float, ...] = (2.5, 1.25, 0.75),
    minor: int = 0,
) -> bytes:
    meta = {
        "sections": [{"dtype": 0, "name": "values", "shape": [len(values)]}],
        "stamp_ns": 81234567891123,
        "start": 0,
        "sub": 3,
        "total": len(values),
        "view": "loss",
    }
    meta_bytes = json.dumps(
        meta,
        separators=(",", ":"),
        sort_keys=True,
        ensure_ascii=False,
        allow_nan=False,
    ).encode("utf-8")
    sec_bytes = struct.pack(f"<{len(values)}f", *values)
    meta_end = 24 + 4 + len(meta_bytes)
    pad_len = (-meta_end) % 8
    frame_len = meta_end + pad_len + len(sec_bytes)
    header = struct.pack(
        "<IHHHHIIHH",
        0x574C4143,
        3,
        minor,
        0x0031,
        0,
        frame_len,
        len(meta_bytes),
        1,
        0,
    )
    return header + struct.pack("<I", len(sec_bytes)) + meta_bytes + (b"\x00" * pad_len) + sec_bytes


class WireFramesGeneratorTest(unittest.TestCase):
    """Tests for generate_wire_frames_reference.py."""

    def setUp(self) -> None:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = pathlib.Path(tmp.name)
        self._write_text(gen_wire_frames.LIVE_NET_H_REL, SYNTHETIC_LIVE_NET_H)
        self._write_text(gen_wire_frames.LIMITS_TOML_REL, SYNTHETIC_LIMITS_TOML)
        self._write_text(gen_wire_frames.WIRE_FRAME_PY_REL, SYNTHETIC_WIRE_FRAME_PY)
        self._write_text(
            gen_wire_frames.INVALID_EXPECT_REL,
            json.dumps(SYNTHETIC_INVALID_EXPECT, indent=2) + "\n",
        )
        self._write_bytes(gen_wire_frames.SERIES_BIN_REL, _build_series_bin())
        self._write_text(gen_wire_frames.DOC_REL, SYNTHETIC_WIRE_FRAMES_MD)

    def _write_text(self, rel: str, content: str) -> None:
        path = self.root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding="utf-8", newline="\n")

    def _write_bytes(self, rel: str, content: bytes) -> None:
        path = self.root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content)

    def _invoke(self, *args: str) -> tuple[int, str, str]:
        out = io.StringIO()
        err = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = gen_wire_frames.main(["--root", str(self.root), *args])
        return code, out.getvalue(), err.getvalue()

    def test_write_idempotency_and_check_pass(self) -> None:
        code, stdout, _ = self._invoke("--check")
        self.assertEqual(code, 1)
        self.assertIn("out of date", stdout)

        code, stdout, stderr = self._invoke("--write")
        self.assertEqual(code, 0, stdout + stderr)
        self.assertIn("Wrote", stdout)
        first_doc = (self.root / gen_wire_frames.DOC_REL).read_text(encoding="utf-8")
        self.assertIn("0000  43 41 4c 57 03 00 00 00 31 00 00 00 a4 00 00 00", first_doc)
        self.assertIn("| 8 | `31 00` | `type` | `0x0031`, series |", first_doc)
        self.assertIn("| 160 | `00 00 40 3f` | `values[2]` | 0.75 |", first_doc)
        self.assertIn(
            '{"sections":[{"dtype":0,"name":"values","shape":[3]}],"stamp_ns":81234567891123,"start":0,"sub":3,"total":3,"view":"loss"}',
            first_doc,
        )

        # Second --write is idempotent.
        code, stdout, stderr = self._invoke("--write")
        self.assertEqual(code, 0, stdout + stderr)
        self.assertIn("already up to date", stdout)
        self.assertEqual((self.root / gen_wire_frames.DOC_REL).read_text(encoding="utf-8"), first_doc)

        # Both explicit --check and default invocation pass.
        for cli_args in (("--check",), ()):
            code, stdout, stderr = self._invoke(*cli_args)
            self.assertEqual(code, 0, stdout + stderr)

    def test_series_bin_byte_change_causes_drift(self) -> None:
        self.assertEqual(self._invoke("--write")[0], 0)

        self._write_bytes(
            gen_wire_frames.SERIES_BIN_REL,
            _build_series_bin(values=(2.5, 1.25, 0.5)),
        )
        code, stdout, _ = self._invoke("--check")
        self.assertEqual(code, 1)
        self.assertIn("out of date", stdout)

        self._write_bytes(
            gen_wire_frames.SERIES_BIN_REL,
            _build_series_bin(minor=1),
        )
        code, stdout, _ = self._invoke("--check")
        self.assertEqual(code, 1)
        self.assertIn("out of date", stdout)

    def test_live_net_magic_change_causes_drift(self) -> None:
        self.assertEqual(self._invoke("--write")[0], 0)
        mutated = SYNTHETIC_LIVE_NET_H.replace("0x574c4143u", "0x574c4144u")
        self._write_text(gen_wire_frames.LIVE_NET_H_REL, mutated)
        code, stdout, _ = self._invoke("--check")
        self.assertEqual(code, 1)
        self.assertIn("magic", stdout.lower())

    def test_live_net_major_change_causes_drift(self) -> None:
        self.assertEqual(self._invoke("--write")[0], 0)
        mutated = SYNTHETIC_LIVE_NET_H.replace(
            "#define CALIPER_NET_PROTOCOL_MAJOR 3u",
            "#define CALIPER_NET_PROTOCOL_MAJOR 4u",
        )
        self._write_text(gen_wire_frames.LIVE_NET_H_REL, mutated)
        code, stdout, _ = self._invoke("--check")
        self.assertEqual(code, 1)
        self.assertIn("major", stdout.lower())

    def test_live_net_max_sections_change_causes_drift(self) -> None:
        self.assertEqual(self._invoke("--write")[0], 0)
        mutated = SYNTHETIC_LIVE_NET_H.replace(
            "#define CALIPER_NET_MAX_SECTIONS        8u",
            "#define CALIPER_NET_MAX_SECTIONS        16u",
        )
        self._write_text(gen_wire_frames.LIVE_NET_H_REL, mutated)
        code, stdout, _ = self._invoke("--check")
        self.assertEqual(code, 1)
        self.assertIn("section", stdout.lower())

    def test_live_net_dtype_change_causes_drift(self) -> None:
        self.assertEqual(self._invoke("--write")[0], 0)
        mutated = SYNTHETIC_LIVE_NET_H.replace(
            "case CALIPER_NET_DTYPE_U8:   return 1u;",
            "case CALIPER_NET_DTYPE_U8:   return 2u;",
        )
        self._write_text(gen_wire_frames.LIVE_NET_H_REL, mutated)
        code, stdout, _ = self._invoke("--check")
        self.assertEqual(code, 1)
        self.assertIn("dtype", stdout.lower())

    def test_live_net_close_code_change_causes_drift(self) -> None:
        self.assertEqual(self._invoke("--write")[0], 0)
        mutated = SYNTHETIC_LIVE_NET_H.replace(
            "#define CALIPER_NET_CLOSE_UNSUPPORTED_MAJOR 4001",
            "#define CALIPER_NET_CLOSE_UNSUPPORTED_MAJOR 4099",
        )
        self._write_text(gen_wire_frames.LIVE_NET_H_REL, mutated)
        code, stdout, _ = self._invoke("--check")
        self.assertEqual(code, 1)
        self.assertIn("4099", stdout)

    def test_trailing_float32_prose_drift_fails(self) -> None:
        self.assertEqual(self._invoke("--write")[0], 0)
        doc_path = self.root / gen_wire_frames.DOC_REL
        text = doc_path.read_text(encoding="utf-8")
        doc_path.write_text(
            text.replace("new Float32Array(buffer, 152, 3)", "new Float32Array(buffer, 160, 3)"),
            encoding="utf-8",
            newline="\n",
        )
        code, stdout, _ = self._invoke("--check")
        self.assertEqual(code, 1)
        self.assertIn("Float32Array", stdout)

    def test_malformed_markers_and_invalid_root_exit_two(self) -> None:
        missing_root = self.root / "nonexistent"
        out = io.StringIO()
        err = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = gen_wire_frames.main(["--root", str(missing_root), "--check"])
        self.assertEqual(code, 2)
        self.assertIn("does not exist", err.getvalue())

        # Missing markers.
        self._write_text(
            gen_wire_frames.DOC_REL,
            SYNTHETIC_WIRE_FRAMES_MD.replace(gen_wire_frames.END_MARKER, ""),
        )
        code, _, stderr = self._invoke("--check")
        self.assertEqual(code, 2)
        self.assertIn("missing markers", stderr)

        # Duplicate begin marker.
        self._write_text(
            gen_wire_frames.DOC_REL,
            SYNTHETIC_WIRE_FRAMES_MD.replace(
                gen_wire_frames.BEGIN_MARKER,
                f"{gen_wire_frames.BEGIN_MARKER}\n{gen_wire_frames.BEGIN_MARKER}",
            ),
        )
        code, _, stderr = self._invoke("--check")
        self.assertEqual(code, 2)
        self.assertIn("duplicated markers", stderr)

        # Reversed markers.
        self._write_text(
            gen_wire_frames.DOC_REL,
            SYNTHETIC_WIRE_FRAMES_MD.replace(
                f"{gen_wire_frames.BEGIN_MARKER}\n{gen_wire_frames.END_MARKER}",
                f"{gen_wire_frames.END_MARKER}\n{gen_wire_frames.BEGIN_MARKER}",
            ),
        )
        code, _, stderr = self._invoke("--check")
        self.assertEqual(code, 2)
        self.assertIn("out of order", stderr)

    def test_cli_checks_real_repository_root(self) -> None:
        script = TOOLS_DOCS / "generate_wire_frames_reference.py"
        proc = subprocess.run(
            [sys.executable, str(script), "--root", str(ROOT), "--check"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)


if __name__ == "__main__":
    unittest.main()

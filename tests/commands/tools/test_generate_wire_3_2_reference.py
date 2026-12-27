"""Unit tests for tools/docs/generate_wire_3_2_reference.py."""

from __future__ import annotations

import contextlib
import io
import json
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parents[3] / "tools"
REPO_ROOT = HERE.parent
if str(HERE / "docs") not in sys.path:
    sys.path.insert(0, str(HERE / "docs"))

import generate_wire_3_2_reference as gen_wire_3_2  # noqa: E402

COLORMAP_NAMES: tuple[str, ...] = (
    "viridis",
    "magma",
    "rdbu",
    "greys",
    "cividis",
    "inferno",
    "plasma",
    "turbo",
    "twilight",
    "coolwarm",
    "batlow",
    "vik",
    "roma",
    "oslo",
    "lajolla",
    "berlin",
)


def _build_mesh_frame(
    values: tuple[float, float, float, float] = (-1.5, -0.5, 0.25, 1.0),
) -> tuple[bytes, dict]:
    positions = (-1.0, -1.0, -0.75, 1.0, -1.0, -0.25, -1.0, 1.0, 0.125, 1.0, 1.0, 0.5)
    indices = (0, 1, 2, 1, 3, 2)
    pos_bytes = struct.pack("<12f", *positions)
    idx_bytes = struct.pack("<6i", *indices)
    val_bytes = struct.pack("<4f", *values)
    meta = {
        "colormap": 0,
        "flags": 0,
        "part": "mesh",
        "path": "surface",
        "sections": [
            {"dtype": 0, "name": "positions", "shape": [4, 3]},
            {"dtype": 4, "name": "indices", "shape": [2, 3]},
            {"dtype": 0, "name": "values", "shape": [4]},
        ],
        "seq": 39,
        "stamp_ns": 81234567893623,
        "stats": [-1.5, 1.0, -1.0, 1.0, -1.0, 1.0, -0.75, 0.5],
        "sub": 2,
        "view": "landscape",
        "vmax": 2.0,
        "vmin": -4.0,
    }
    meta_bytes = json.dumps(meta, sort_keys=True, separators=(",", ":")).encode("utf-8")
    sec_lens = (len(pos_bytes), len(idx_bytes), len(val_bytes))
    meta_end = 24 + 4 * len(sec_lens) + len(meta_bytes)
    pad_len = ((meta_end + 7) // 8) * 8 - meta_end
    frame_len = meta_end + pad_len + sum(sec_lens)
    header = struct.pack("<IHHHHIIHH", 0x574C4143, 3, 2, 0x0070, 0, frame_len, len(meta_bytes), 3, 0)
    lens_blob = struct.pack("<3I", *sec_lens)
    frame = header + lens_blob + meta_bytes + (b"\x00" * pad_len) + pos_bytes + idx_bytes + val_bytes
    return frame, meta


def _synthetic_live_net_h() -> str:
    cmap_lines = "\n".join(
        f"#define CALIPER_NET_COLORMAP_{name.upper()} {idx}" for idx, name in enumerate(COLORMAP_NAMES)
    )
    return (
        "#define CALIPER_NET_PROTOCOL_MAJOR 3u\n"
        "#define CALIPER_NET_PROTOCOL_MINOR 1u\n"
        "#define CALIPER_NET_MAGIC 0x574c4143u\n"
        "#define CALIPER_NET_HEADER_BYTES 24u\n"
        "#define CALIPER_NET_SECTION_ALIGN 8u\n"
        "typedef enum CaliperNetDType {\n"
        "    CALIPER_NET_DTYPE_F32 = 0,\n"
        "    CALIPER_NET_DTYPE_I32 = 4,\n"
        "    CALIPER_NET_DTYPE_U8 = 5\n"
        "} CaliperNetDType;\n"
        f"{cmap_lines}\n"
        '#define CALIPER_NET_CAP_SESSION_ENDS "session_ends"\n'
        '#define CALIPER_NET_CAP_EVENTS "events"\n'
        '#define CALIPER_NET_CAP_ARROW_IPC "arrow_ipc"\n'
        '#define CALIPER_NET_CAP_CONTROLS "controls"\n'
        '#define CALIPER_NET_CAP_SELECTION "selection"\n'
        "#define CALIPER_NET_PARAM_TEXT_MAX 4096u\n"
        "static inline uint32_t caliper_net_dtype_size(int32_t dtype) {\n"
        "    switch (dtype) {\n"
        "        case CALIPER_NET_DTYPE_F32: return 4u;\n"
        "        case CALIPER_NET_DTYPE_I32: return 4u;\n"
        "        case CALIPER_NET_DTYPE_U8: return 1u;\n"
        "        case 6: return 2u;\n"
        "        default: return 0u;\n"
        "    }\n"
        "}\n"
        "#define CALIPER_NET_MINOR_3_2 2u\n"
        '#define CALIPER_NET_CAP_FINISHED_RUNS "finished_runs"\n'
        '#define CALIPER_NET_CAP_EVAL_FULL_OCCLUDE "eval_full_occlude"\n'
        '#define CALIPER_NET_CAP_SCENES "scenes"\n'
        "#define CALIPER_NET_KIND_SCENE 6\n"
        "#define CALIPER_NET_MSG_SCENE_UPDATE 0x0070u\n"
        "#define CALIPER_NET_MSG_SCENE_TRANSFORMS 0x0071u\n"
        "#define CALIPER_NET_MSG_SCENE_CLEAR 0x0072u\n"
        "#define CALIPER_NET_MSG_SCENE_CLASSES 0x0073u\n"
        "#define CALIPER_NET_DTYPE_U16 6\n"
        "#define CALIPER_NET_PATH_MAX 255u\n"
        "#define CALIPER_NET_MIN_SPEED 0.0625\n"
        "#define CALIPER_NET_MAX_SPEED 64u\n"
        '#define CALIPER_NET_CAP_TIMELINES "timelines"\n'
        '#define CALIPER_NET_CAP_TEXT "text"\n'
        '#define CALIPER_NET_CAP_BARS "bars"\n'
        '#define CALIPER_NET_CAP_RECORDINGS "recordings"\n'
        "#define CALIPER_NET_KIND_TEXT 7\n"
        "#define CALIPER_NET_KIND_BARS 8\n"
        "#define CALIPER_NET_MSG_TEXT 0x0074u\n"
        "#define CALIPER_NET_MSG_RECORDINGS 0x0078u\n"
        "#define CALIPER_NET_MSG_RECORDING_OPEN 0x0079u\n"
        "#define CALIPER_NET_MSG_CURSOR 0x007Au\n"
        "#define CALIPER_NET_MSG_TIME_STATE 0x007Bu\n"
        '#define CALIPER_NET_ERR_UNKNOWN_RECORDING "unknown_recording"\n'
        '#define CALIPER_NET_ERR_BAD_RECORDING "bad_recording"\n'
        '#define CALIPER_NET_ERR_NOT_SEEKABLE "not_seekable"\n'
        '#define CALIPER_NET_ERR_BAD_CURSOR "bad_cursor"\n'
        '#define CALIPER_NET_CAP_PROGRAMS "programs"\n'
        '#define CALIPER_NET_CAP_INTERVENTIONS "interventions"\n'
        "#define CALIPER_NET_MSG_PROGRAM 0x0080u\n"
        "#define CALIPER_NET_MSG_PROGRAM_STATE 0x0081u\n"
        "#define CALIPER_NET_MAX_PROGRAMS 16u\n"
        '#define CALIPER_NET_CAP_RESOURCES "resources"\n'
        '#define CALIPER_NET_CAP_SCENE_PIECES "scene_pieces"\n'
        "#define CALIPER_NET_MSG_RESOURCE 0x0082u\n"
        "#define CALIPER_NET_MAX_RESOURCES 8u\n"
        '#define CALIPER_NET_CAP_TEXT_PARAMS "text_params"\n'
        '#define CALIPER_NET_CAP_INTERPRETATION "interpretation"\n'
        '#define CALIPER_NET_CAP_AUDIO "audio"\n'
        "#define CALIPER_NET_KIND_AUDIO 9\n"
        "#define CALIPER_NET_AUDIO_MIN_RATE_HZ 8000u\n"
        "#define CALIPER_NET_AUDIO_MAX_FRAMES 16760832u\n"
    )


def _synthetic_limits_toml() -> str:
    return (
        "schema_version = 1\n\n"
        "[limit.scene_path_max]\n"
        'status = "active"\n'
        "value = 255\n"
        "copies = [\n"
        '    { file = "sdk/c/include/caliper/live_net.h", pattern = \'#define CALIPER_NET_PATH_MAX\\s+(?P<value>\\d+)u\' },\n'
        "]\n\n"
        "[limit.wire_max_speed]\n"
        'status = "active"\n'
        "value = 64\n"
        "copies = [\n"
        '    { file = "sdk/c/include/caliper/live_net.h", pattern = \'#define CALIPER_NET_MAX_SPEED\\s+(?P<value>\\d+)u\' },\n'
        "]\n\n"
        "[limit.wire_min_speed]\n"
        'status = "active"\n'
        "value = 0.0625\n"
        "copies = [\n"
        '    { file = "sdk/c/include/caliper/live_net.h", pattern = \'#define CALIPER_NET_MIN_SPEED\\s+(?P<value>\\d+\\.\\d+)\' },\n'
        "]\n\n"
        "[limit.program_max_programs]\n"
        'status = "active"\n'
        "value = 16\n"
        "copies = [\n"
        '    { file = "sdk/c/include/caliper/live_net.h", pattern = \'#define CALIPER_NET_MAX_PROGRAMS\\s+(?P<value>\\d+)u\' },\n'
        "]\n\n"
        "[limit.wire_resource_max_count]\n"
        'status = "active"\n'
        "value = 8\n"
        "copies = [\n"
        '    { file = "sdk/c/include/caliper/live_net.h", pattern = \'#define CALIPER_NET_MAX_RESOURCES\\s+(?P<value>\\d+)u\' },\n'
        "]\n\n"
        "[limit.wire_param_text_max]\n"
        'status = "active"\n'
        "value = 4096\n"
        "copies = [\n"
        '    { file = "sdk/c/include/caliper/live_net.h", pattern = \'#define CALIPER_NET_PARAM_TEXT_MAX\\s+(?P<value>\\d+)u\' },\n'
        "]\n"
    )


def _synthetic_piece_tomls() -> dict[str, str]:
    return {
        "points": (
            'name = "points"\nversion = 1\n'
            "[[resources]]\n"
            'id = "points"\nkind = "buffer"\nstruct = "Point"\n'
            'fields = ["position: vec4<f32>", "bits: u32", "index: u32"]\n'
        ),
        "lines": (
            'name = "lines"\nversion = 1\n'
            "[[resources]]\n"
            'id = "segments"\nkind = "buffer"\nstruct = "Segment"\n'
            'fields = ["ax: f32", "ay: f32", "az: f32", "ca: u32", "bx: f32", "by: f32", "bz: f32", "cb: u32"]\n'
            "[[resources]]\n"
            'id = "picks"\nkind = "buffer"\nstruct = "PickIndices"\n'
            'fields = ["index_a: u32", "index_b: u32"]\n'
            "[[resources]]\n"
            'id = "info"\nkind = "buffer"\nstruct = "Info"\n'
            'fields = ["lo: f32", "hi: f32", "flags: u32"]\n'
            "[[resources]]\n"
            'id = "scratch"\nkind = "buffer"\nelement = "u32"\npublish = false\n'
        ),
        "arrows": (
            'name = "arrows"\nversion = 1\n'
            "[[resources]]\n"
            'id = "arrows"\nkind = "buffer"\nstruct = "Arrow"\n'
            'fields = ["ox: f32", "oy: f32", "oz: f32", "color: u32", "vx: f32", "vy: f32", "vz: f32", "index: u32"]\n'
            "[[resources]]\n"
            'id = "info"\nkind = "buffer"\nstruct = "Info"\n'
            'fields = ["lo: f32", "hi: f32", "flags: u32"]\n'
            "[[resources]]\n"
            'id = "scratch"\nkind = "buffer"\nelement = "u32"\npublish = false\n'
        ),
        "boxes": (
            'name = "boxes"\nversion = 1\n'
            "[[resources]]\n"
            'id = "boxes"\nkind = "buffer"\nstruct = "Box"\n'
            'fields = ["c: vec4<f32>", "h: vec4<f32>", "r: vec4<f32>", "a: u32", "b: u32", "i: u32", "l: u32"]\n'
            "[[resources]]\n"
            'id = "alpha_seen"\nkind = "buffer"\nelement = "u32"\npublish = false\n'
            "[[resources]]\n"
            'id = "names"\nkind = "buffer"\nstruct = "Name"\n'
            'fields = ["b0: vec4<u32>", "b1: vec4<u32>", "b2: vec4<u32>", "b3: vec4<u32>"]\n'
        ),
        "mesh": (
            'name = "mesh"\nversion = 1\n'
            "[[resources]]\n"
            'id = "vertices"\nkind = "buffer"\nstruct = "Vertex"\n'
            'fields = ["px: f32", "py: f32", "pz: f32", "v: f32", "nx: f32", "ny: f32", "nz: f32", "c: u32"]\n'
            "[[resources]]\n"
            'id = "attributes"\nkind = "buffer"\nstruct = "Attributes"\n'
            'fields = ["index: u32", "u: f32", "v: f32"]\n'
            "[[resources]]\n"
            'id = "info"\nkind = "buffer"\nelement = "u32"\n'
            "[[resources]]\n"
            'id = "faces"\nkind = "buffer"\nelement = "u32"\n'
            "[[resources]]\n"
            'id = "tex"\nkind = "texture"\nformat = "rgba8unorm"\n'
        ),
        "depth": (
            'name = "depth"\nversion = 1\n'
            "[[resources]]\n"
            'id = "pixels"\nkind = "texture"\nformat = "r32uint"\n'
            "[[resources]]\n"
            'id = "info"\nkind = "buffer"\nstruct = "DepthInfo"\n'
            'fields = ["s: vec4<u32>", "c0: vec4<f32>", "c1: vec4<f32>", "c2: vec4<f32>", "c3: vec4<f32>", "r: vec4<f32>"]\n'
            "[[resources]]\n"
            'id = "spans"\nkind = "buffer"\nelement = "vec4<f32>"\npublish = false\n'
        ),
        "segmentation": (
            'name = "segmentation"\nversion = 1\n'
            "[[resources]]\n"
            'id = "pixels"\nkind = "texture"\nformat = "r32uint"\n'
            "[[resources]]\n"
            'id = "palette"\nkind = "buffer"\nstruct = "ClassColor"\n'
            'fields = ["rgba: u32"]\n'
            "[[resources]]\n"
            'id = "info"\nkind = "buffer"\nstruct = "MaskInfo"\n'
            'fields = ["s: vec4<u32>", "c0: vec4<f32>", "c1: vec4<f32>", "c2: vec4<f32>", "c3: vec4<f32>"]\n'
        ),
        "image": (
            'name = "image"\nversion = 1\n'
            "[[resources]]\n"
            'id = "pixels"\nkind = "texture"\nformat = "rgba8unorm"\n'
            "[[resources]]\n"
            'id = "info"\nkind = "buffer"\nstruct = "ImageInfo"\n'
            'fields = ["s: vec4<u32>", "c0: vec4<f32>", "c1: vec4<f32>", "c2: vec4<f32>", "c3: vec4<f32>"]\n'
        ),
    }


def _synthetic_wire_programs_py() -> str:
    return (
        'PROGRAM_SET, PROGRAM_REMOVE, PROGRAM_PARAMS = "set", "remove", "params"\n\n'
        "class Program:\n"
        "    @classmethod\n"
        "    def from_frame(cls, f):\n"
        "        m = f.meta\n"
        '        _req(m, "request_id", None, "")\n'
        '        _req(m, "op", lambda v: v in (PROGRAM_SET, PROGRAM_REMOVE, PROGRAM_PARAMS), "")\n'
        '        _req(m, "id", None, "")\n'
        '        _req(m, "params", None, "")\n'
        '        _req(m, "declaration", None, "")\n'
        '        (_req if True else _opt)(m, "scene", None, "")\n'
        '        _req(m, "sha256", None, "")\n\n'
        "def _program_instance(cls, f, rid, pid):\n"
        "    m = f.meta\n"
        '    _req(m, "piece", None, "")\n'
        '    _req(m, "manifest", None, "")\n'
        '    _opt(m, "bind", None, "")\n'
        '    _opt(m, "params", None, "")\n'
        '    _opt(m, "panel", None, "")\n'
        '    _opt(m, "segments", None, "")\n'
    )


def _synthetic_doc() -> str:
    return (
        "# Caliper Net 3.2\n\n"
        "## Implementation Status\n\n"
        "| Piece | Built |\n"
        "|---|---|\n"
        "| Capability | `scenes`, `scene_pieces`, `timelines`, `programs`, `interventions`, "
        "`resources`, `text_params`, `interpretation`, `session_ends`, `finished_runs`, "
        "`eval_full_occlude`, and `audio` |\n"
        "| Kind | `scene` (6) and `audio` (9) |\n"
        "| Colormaps | All 16 live wire colormaps (`0` to `15`), generated from `tools/colors/shared_colors.json` |\n\n"
        "## Dtype `u16`\n\n"
        "| Id | Name | Item size | numpy | TypedArray |\n"
        "|---|---|---|---|---|\n"
        "| 6 | `u16` | 2 | `<u2` | `Uint16Array` |\n\n"
        "## Message Types\n\n"
        "| Id | Name | Direction | Sections | Answer |\n"
        "|---|---|---|---|---|\n"
        "| `0x0070` | `scene_update` | p | s | |\n"
        "| `0x0071` | `scene_transforms` | p | s | |\n"
        "| `0x0072` | `scene_clear` | p | s | |\n"
        "| `0x0073` | `scene_classes` | p | s | |\n"
        "| `0x0074` | `text` | p | s | |\n"
        "| `0x0078` | `recordings` | s | none | |\n"
        "| `0x0079` | `recording_open` | v | none | |\n"
        "| `0x007a` | `cursor` | v | none | |\n"
        "| `0x007b` | `time_state` | s | none | |\n"
        "| `0x0080` | `program` | v | s | |\n"
        "| `0x0081` | `program_state` | p | none | |\n"
        "| `0x0082` | `resource` | p | s | |\n\n"
        "### Piece Form\n\n"
        "| Piece | Resource | Element | Bytes of One Element |\n"
        "|---|---|---|---|\n"
        "| `points@1` | `points` | point record | 32 |\n"
        "| `lines@1` | `segments`, `picks`, `info` | segment records | 32, 8, 12 |\n"
        "| `arrows@1` | `arrows`, `info` | arrow records | 32, 12 |\n"
        "| `boxes@1` | `boxes`, `names` | box records | 64, 64 |\n"
        "| `mesh@1` | `vertices`, `attributes`, `info`, `faces`, `tex` | mesh records | 32, 12, 4, 4, 4 |\n"
        "| `depth@1` | `pixels`, `info` | depth records | 4, 96 |\n"
        "| `segmentation@1` | `pixels`, `palette`, `info` | mask records | 4, 4, 80 |\n"
        "| `image@1` | `pixels` | image texels | 4 |\n"
        "| `image@1` | `info` | image info | 80 |\n\n"
        "## Limits\n\n"
        "| Constant | Value | Meaning |\n"
        "|---|---|---|\n"
        "| `CALIPER_NET_PATH_MAX` | 255 | Bytes of an entity path |\n"
        "| `CALIPER_NET_MAX_SPEED` | 64 | Fastest playback, slowest `CALIPER_NET_MIN_SPEED` is 1/16 |\n\n"
        "## Error Codes and Check Order\n\n"
        "| Code | Meaning |\n"
        "|---|---|\n"
        "| `unknown_recording` | Unknown recording |\n"
        "| `bad_recording` | Invalid recording |\n"
        "| `not_seekable` | Not seekable |\n"
        "| `bad_cursor` | Invalid cursor |\n\n"
        "## Timelines, Text Logs, Bar Charts and Recordings\n\n"
        "| Capability | Adds |\n"
        "|---|---|\n"
        "| `timelines` | Timeline stamps |\n"
        "| `text` | The kind `text` (7) and TEXT |\n"
        "| `bars` | The kind `bars` (8) |\n"
        "| `recordings` | Recording messages |\n\n"
        "## GPU Programs and Interventions\n\n"
        "| Capability | Adds |\n"
        "|---|---|\n"
        "| `programs` | PROGRAM and PROGRAM_STATE |\n"
        "| `interventions` | Interventions |\n\n"
        "### `program`\n\n"
        "| Key | Type | Meaning |\n"
        "|---|---|---|\n"
        "| `request_id` | integer | Request id |\n"
        "| `op` | string | `set`, `remove` or `params` |\n"
        "| `id` | string | Program id |\n"
        "| `declaration` | object | Program declaration |\n"
        "| `scene` | string | Scene name |\n"
        "| `sha256` | string | Source digest |\n"
        "| `params` | object | Parameter map |\n\n"
        "### Program Limits\n\n"
        "| Constant | Value | Meaning |\n"
        "|---|---|---|\n"
        "| `CALIPER_NET_MAX_PROGRAMS` | 16 | Programs per producer |\n\n"
        "### Instance Form of `program`\n\n"
        "| Key | Type | Meaning |\n"
        "|---|---|---|\n"
        "| `piece` | object | Piece pin |\n"
        "| `manifest` | object | Piece manifest |\n"
        "| `bind` | object | Input bindings |\n"
        "| `params` | object | Parameter map |\n"
        "| `panel` | string | Panel id |\n"
        "| `segments` | array | Common segments |\n\n"
        "### Resource Flow\n\n"
        "| Constant | Value | Meaning |\n"
        "|---|---|---|\n"
        "| `CALIPER_NET_MAX_RESOURCES` | 8 | Resources per program |\n\n"
        "## Control Extensions\n\n"
        "- **`text_params` (`CALIPER_NET_CAP_TEXT_PARAMS`):** Text parameters.\n"
        "- **`interpretation` (`CALIPER_NET_CAP_INTERPRETATION`):** Interpretation requests.\n"
        "- **`session_ends` (`CALIPER_NET_CAP_SESSION_ENDS`):** End reasons.\n"
        "- **`finished_runs` (`CALIPER_NET_CAP_FINISHED_RUNS`):** Finished state.\n"
        "- **`eval_full_occlude` (`CALIPER_NET_CAP_EVAL_FULL_OCCLUDE`):** Occlusion tables.\n\n"
        "| Constant | Value | Meaning |\n"
        "|---|---|---|\n"
        "| `CALIPER_NET_PARAM_TEXT_MAX` | 4,096 | Parameter text bytes |\n\n"
        "## Audio Views\n\n"
        "Capability `audio` (`CALIPER_NET_CAP_AUDIO`) adds kind `9` (`CALIPER_NET_KIND_AUDIO`).\n\n"
        "### Audio Limits\n\n"
        "| Constant | Value | Meaning |\n"
        "|---|---|---|\n"
        "| `CALIPER_NET_AUDIO_MIN_RATE_HZ` | 8,000 | Minimum sample rate |\n"
        "| `CALIPER_NET_AUDIO_MAX_FRAMES` | 16,760,832 | Largest mono clip |\n\n"
        "## Wire Colormaps\n\n"
        "The wire protocol supports 16 shared colormaps (`0` through `15`). "
        "Indices `0` through `7` are `viridis`, `magma`, `rdbu`, `greys`, `cividis`, `inferno`, `plasma`, and `turbo`. "
        "Indices `8` through `15` are `twilight`, `coolwarm`, `batlow`, `vik`, `roma`, `oslo`, `lajolla`, and `berlin`.\n\n"
        "## Golden Frames\n\n"
        "Fixtures include `audio_snapshot`, `scene_update_points_piece`, and `*_bundle`.\n\n"
        "This is `v3_2/scene_update_mesh.bin`.\n\n"
        f"{gen_wire_3_2.BEGIN_MARKER}\n"
        "placeholder\n"
        f"{gen_wire_3_2.END_MARKER}\n"
    )


class Wire32ReferenceGeneratorTest(unittest.TestCase):
    def setUp(self) -> None:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self._write(gen_wire_3_2.LIVE_NET_H_REL, _synthetic_live_net_h())
        self._write(gen_wire_3_2.LIMITS_TOML_REL, _synthetic_limits_toml())
        self._write(gen_wire_3_2.WIRE_PROGRAMS_PY_REL, _synthetic_wire_programs_py())
        self._write(gen_wire_3_2.DOC_REL, _synthetic_doc())

        colors = {
            "colormaps": {
                "entries": [
                    {"id": idx, "name": name, "live_wire_v3": True}
                    for idx, name in enumerate(COLORMAP_NAMES)
                ]
            }
        }
        self._write(gen_wire_3_2.SHARED_COLORS_REL, json.dumps(colors, indent=2) + "\n")

        for name, toml_text in _synthetic_piece_tomls().items():
            self._write(f"{gen_wire_3_2.PIECES_DIR_REL}/{name}/1/piece.toml", toml_text)

        mesh_bytes, mesh_meta = _build_mesh_frame()
        self._write_bytes(gen_wire_3_2.MESH_BIN_REL, mesh_bytes)
        self._write(f"{gen_wire_3_2.FIXTURES_DIR_REL}/scene_update_mesh.json", json.dumps(mesh_meta) + "\n")
        for stem in ("audio_snapshot", "scene_update_points_piece", "scene_update_points_bundle"):
            self._write_bytes(f"{gen_wire_3_2.FIXTURES_DIR_REL}/{stem}.bin", b"CALW")
            self._write(f"{gen_wire_3_2.FIXTURES_DIR_REL}/{stem}.json", "{}\n")

    def _write(self, rel: str, text: str) -> Path:
        path = self.root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8", newline="\n")
        return path

    def _write_bytes(self, rel: str, data: bytes) -> Path:
        path = self.root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        return path

    def _run_cli(self, *args: str) -> tuple[int, str, str]:
        out_buf = io.StringIO()
        err_buf = io.StringIO()
        with contextlib.redirect_stdout(out_buf), contextlib.redirect_stderr(err_buf):
            code = gen_wire_3_2.main(["--root", str(self.root), *args])
        return code, out_buf.getvalue(), err_buf.getvalue()

    def test_write_idempotent_and_check_passes(self) -> None:
        code, _, err = self._run_cli("--check")
        self.assertEqual(code, 1)
        self.assertIn("out of date", err)

        code, out, err = self._run_cli("--write")
        self.assertEqual(code, 0, err)
        self.assertIn("Updated", out)

        doc_path = self.root / gen_wire_3_2.DOC_REL
        first_written = doc_path.read_text(encoding="utf-8")
        self.assertIn("0000  43 41 4c 57 03 00 02 00 70 00 00 00 c8 01 00 00", first_written)
        self.assertIn("| 8 | `70 00` | `type` | `0x0070`, scene_update |", first_written)
        self.assertIn(
            "| 36 | `7b 22` to `30 7d` | metadata | 328 bytes, ending at offset 364, then 4 bytes of padding |",
            first_written,
        )
        self.assertIn(
            "| 368 | `00 00 80 bf` \u2026 | `positions` f32 (4, 3) | "
            "(\u22121, \u22121, \u22120.75), (1, \u22121, \u22120.25), (\u22121, 1, 0.125), (1, 1, 0.5) |",
            first_written,
        )
        self.assertIn("| 416 | `00 00 00 00` \u2026 | `indices` i32 (2, 3) | (0, 1, 2), (1, 3, 2) |", first_written)
        self.assertIn(
            "| 440 | `00 00 c0 bf` \u2026 | `values` f32 (4,) | \u22121.5, \u22120.5, 0.25, 1 |",
            first_written,
        )
        self.assertIn("The metadata, in canonical form:", first_written)

        code, _, err = self._run_cli("--write")
        self.assertEqual(code, 0, err)
        self.assertEqual(doc_path.read_text(encoding="utf-8"), first_written)

        code, out, err = self._run_cli("--check")
        self.assertEqual(code, 0, err)
        self.assertIn("complete and up to date", out)

        code, _, err = self._run_cli()
        self.assertEqual(code, 0, err)

        proc = subprocess.run(
            [sys.executable, str(HERE / "docs" / "generate_wire_3_2_reference.py"), "--root", str(self.root), "--check"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)

    def test_drift_on_mesh_fixture_change(self) -> None:
        code, _, err = self._run_cli("--write")
        self.assertEqual(code, 0, err)

        changed_bytes, _ = _build_mesh_frame(values=(-2.0, -0.5, 0.25, 1.0))
        self._write_bytes(gen_wire_3_2.MESH_BIN_REL, changed_bytes)

        code, _, err = self._run_cli("--check")
        self.assertEqual(code, 1)
        self.assertIn("out of date", err)

        code, _, err = self._run_cli("--write")
        self.assertEqual(code, 0, err)
        updated = (self.root / gen_wire_3_2.DOC_REL).read_text(encoding="utf-8")
        self.assertIn("\u22122, \u22120.5, 0.25, 1", updated)

    def test_drift_on_live_net_limit_and_limits_toml_change(self) -> None:
        self.assertEqual(self._run_cli("--write")[0], 0)

        original_h = (self.root / gen_wire_3_2.LIVE_NET_H_REL).read_text(encoding="utf-8")
        self._write(
            gen_wire_3_2.LIVE_NET_H_REL,
            original_h.replace("#define CALIPER_NET_PATH_MAX 255u", "#define CALIPER_NET_PATH_MAX 511u"),
        )
        code, _, err = self._run_cli("--check")
        self.assertEqual(code, 1)
        self.assertIn("CALIPER_NET_PATH_MAX", err)
        self.assertEqual(self._run_cli("--write")[0], 1)

        self._write(gen_wire_3_2.LIVE_NET_H_REL, original_h)
        original_toml = (self.root / gen_wire_3_2.LIMITS_TOML_REL).read_text(encoding="utf-8")
        self._write(gen_wire_3_2.LIMITS_TOML_REL, original_toml.replace("value = 255", "value = 511", 1))
        code, _, err = self._run_cli("--check")
        self.assertEqual(code, 1)
        self.assertIn("registry/limits.toml", err)

    def test_drift_on_message_id_kind_and_capability_change(self) -> None:
        self.assertEqual(self._run_cli("--write")[0], 0)

        original_h = (self.root / gen_wire_3_2.LIVE_NET_H_REL).read_text(encoding="utf-8")
        self._write(
            gen_wire_3_2.LIVE_NET_H_REL,
            original_h.replace(
                "#define CALIPER_NET_MSG_SCENE_TRANSFORMS 0x0071u",
                "#define CALIPER_NET_MSG_SCENE_TRANSFORMS 0x0075u",
            ),
        )
        code, _, err = self._run_cli("--check")
        self.assertEqual(code, 1)
        self.assertIn("scene_transforms", err)

        self._write(
            gen_wire_3_2.LIVE_NET_H_REL,
            original_h.replace("#define CALIPER_NET_KIND_SCENE 6", "#define CALIPER_NET_KIND_SCENE 10"),
        )
        code, _, err = self._run_cli("--check")
        self.assertEqual(code, 1)
        self.assertIn("kind `scene`", err)

        self._write(
            gen_wire_3_2.LIVE_NET_H_REL,
            original_h.replace('#define CALIPER_NET_CAP_AUDIO "audio"', '#define CALIPER_NET_CAP_AUDIO "audio_v2"'),
        )
        code, _, err = self._run_cli("--check")
        self.assertEqual(code, 1)
        self.assertIn("audio_v2", err)

    def test_drift_on_piece_toml_stride_change(self) -> None:
        self.assertEqual(self._run_cli("--write")[0], 0)

        points_rel = f"{gen_wire_3_2.PIECES_DIR_REL}/points/1/piece.toml"
        original = (self.root / points_rel).read_text(encoding="utf-8")
        self._write(
            points_rel,
            original.replace(
                'fields = ["position: vec4<f32>", "bits: u32", "index: u32"]',
                'fields = ["position: vec4<f32>", "extra: vec4<f32>", "bits: u32", "index: u32"]',
            ),
        )
        code, _, err = self._run_cli("--check")
        self.assertEqual(code, 1)
        self.assertIn("points@1", err)

    def test_drift_on_shared_colors_change(self) -> None:
        self.assertEqual(self._run_cli("--write")[0], 0)

        colors_path = self.root / gen_wire_3_2.SHARED_COLORS_REL
        data = json.loads(colors_path.read_text(encoding="utf-8"))
        data["colormaps"]["entries"][15]["name"] = "custom"
        self._write(gen_wire_3_2.SHARED_COLORS_REL, json.dumps(data) + "\n")

        code, _, err = self._run_cli("--check")
        self.assertEqual(code, 1)
        self.assertIn("Wire Colormaps", err)

    def test_drift_on_missing_golden_fixture_and_program_keys(self) -> None:
        self.assertEqual(self._run_cli("--write")[0], 0)

        stem_bin = self.root / gen_wire_3_2.FIXTURES_DIR_REL / "audio_snapshot.bin"
        saved = stem_bin.read_bytes()
        stem_bin.unlink()
        code, _, err = self._run_cli("--check")
        self.assertEqual(code, 1)
        self.assertIn("audio_snapshot", err)

        stem_bin.write_bytes(saved)
        doc_text = (self.root / gen_wire_3_2.DOC_REL).read_text(encoding="utf-8")
        self._write(gen_wire_3_2.DOC_REL, doc_text.replace("| `params` | object | Parameter map |\n", "", 1))
        code, _, err = self._run_cli("--check")
        self.assertEqual(code, 1)
        self.assertIn("omits `params`", err)

    def test_malformed_markers_and_invalid_root_exit_two(self) -> None:
        doc_text = (self.root / gen_wire_3_2.DOC_REL).read_text(encoding="utf-8")

        self._write(gen_wire_3_2.DOC_REL, doc_text.replace(gen_wire_3_2.END_MARKER, ""))
        self.assertEqual(self._run_cli("--check")[0], 2)

        self._write(
            gen_wire_3_2.DOC_REL,
            doc_text.replace(gen_wire_3_2.BEGIN_MARKER, f"{gen_wire_3_2.BEGIN_MARKER}\n{gen_wire_3_2.BEGIN_MARKER}"),
        )
        self.assertEqual(self._run_cli("--check")[0], 2)

        reversed_doc = doc_text.replace(gen_wire_3_2.BEGIN_MARKER, "__TMP__").replace(
            gen_wire_3_2.END_MARKER, gen_wire_3_2.BEGIN_MARKER
        ).replace("__TMP__", gen_wire_3_2.END_MARKER)
        self._write(gen_wire_3_2.DOC_REL, reversed_doc)
        self.assertEqual(self._run_cli("--check")[0], 2)

        self._write(gen_wire_3_2.DOC_REL, doc_text)
        (self.root / gen_wire_3_2.LIVE_NET_H_REL).unlink()
        self.assertEqual(self._run_cli("--check")[0], 2)

        missing_root = self.root / "does_not_exist"
        out_buf = io.StringIO()
        err_buf = io.StringIO()
        with contextlib.redirect_stdout(out_buf), contextlib.redirect_stderr(err_buf):
            code = gen_wire_3_2.main(["--root", str(missing_root), "--check"])
        self.assertEqual(code, 2)

    def test_real_repository_root_passes(self) -> None:
        out_buf = io.StringIO()
        err_buf = io.StringIO()
        with contextlib.redirect_stdout(out_buf), contextlib.redirect_stderr(err_buf):
            code = gen_wire_3_2.main(["--root", str(REPO_ROOT), "--check"])
        self.assertEqual(code, 0, err_buf.getvalue())


if __name__ == "__main__":
    unittest.main()

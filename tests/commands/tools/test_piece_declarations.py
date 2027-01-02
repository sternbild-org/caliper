"""The blueprint schema and the native piece types must accept the same choices."""

import json
import re
import tomllib
import unittest
from pathlib import Path

from tools.boundaries.native_source import STRING_LITERAL
from tools.docs import generate_piece_reference as piece
from tools.docs.readers import native_tables

ROOT = Path(__file__).resolve().parents[3]


class HeaderDeclarations(unittest.TestCase):
    def test_piece_limits_with_cpp_expressions_match_the_registry(self):
        header = native_tables.source(ROOT, piece.PIECE_H_REL)
        limits = tomllib.loads((ROOT / piece.LIMITS_REL).read_text(encoding="utf-8"))["limit"]
        # The registry patterns for these constants check the expression spelling.
        # The piece reference also knows the value of a shift or a grouped integer.
        declarations = {match[1]: line.partition("=")[2].partition(";")[0]
                        for line in header.splitlines() if (match := piece.CONSTANT_RE.fullmatch(line.rstrip()))}
        for name, key in (("kSampleBytes", "piece_max_sample_bytes"), ("kVerticesMax", "piece_max_vertices")):
            actual = piece.eval_cpp_expr(declarations[name]).partition(" ")[0]
            self.assertEqual(actual, f"{limits[key]['value']:,}", f"{name} differs from {piece.LIMITS_REL} {key}")

    def test_manifest_choices_match_the_native_types(self):
        header = native_tables.source(ROOT, piece.PIECE_H_REL)
        schema = json.loads((ROOT / piece.SCHEMA_REL).read_text(encoding="utf-8"))
        defs = schema["$defs"]
        inputs = defs["piece_input"]["properties"]
        resources = defs["piece_resource"]["properties"]
        draw = defs["piece_draw"]["properties"]
        draw_pass = defs["piece_draw_pass"]["properties"]
        fields = {
            "InputKind": inputs["kind"],
            "ParamType": defs["piece_param"]["properties"]["type"],
            "PieceFrom": defs["program_instance"]["properties"]["piece"]["properties"]["from"],
            "ResourceKind": resources["kind"],
            "PassKind": draw_pass["kind"],
            "DrawTopology": draw_pass["topology"],
            "DrawBlend": draw_pass["blend"],
            "DrawDepth": draw_pass["depth"],
            "CameraMode": draw["camera"],
            "BufferReset": draw["buffers"]["items"]["properties"]["reset"],
            "TextAlign": draw["text"]["properties"]["align"],
        }
        members = {
            name: native_tables.members(header, name)
            for name in re.findall(r"^enum class (\w+)\s*\{", header, re.MULTILINE)
        }
        self.assertEqual(fields.keys(), members.keys())
        for name, field in fields.items():
            values = ["inline" if word == "inline_piece" else word for word in members[name]]
            self.assertCountEqual(field["enum"], values, name)

        dtypes = re.match(r"\^\(([\w|]+)\)", inputs["dtype"]["pattern"])
        arrays = {"kTensorDtypes": dtypes[1].split("|"), "kTextureFormats": resources["format"]["enum"]}
        for key, choices in arrays.items():
            values = native_tables.body(header, key)
            self.assertEqual(choices, STRING_LITERAL.findall(values), key)

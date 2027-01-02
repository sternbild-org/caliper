"""Check the source declarations behind schema tables in a temporary tree."""

import json
import re
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.readers import native_tables, schemas
from tools.docs.readers.registry import active

ROOT = Path(__file__).parents[3]


class SchemaTables(unittest.TestCase):
    def setUp(self):
        directory = TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)

    def declare(self, path, data):
        source = self.root / path
        source.parent.mkdir(parents=True, exist_ok=True)
        source.write_text(json.dumps(data), encoding="utf-8")

    def test_blueprint_and_manifest_byte_counts_match_the_registered_values(self):
        source, limits = active(ROOT, "limits")
        # A pattern for the spelling of a product or shift cannot check the value in bytes.
        constant = re.compile(r"^(?:inline )?constexpr std::\w+ k\w+ = ([^;]+);", re.M)
        for key in ("blueprint_max_text_bytes", "blueprint_panel_array_bytes",
                    "instrument_manifest_max_bytes", "piece_manifest_max_bytes"):
            expected = native_tables.byte_size(str(limits[key]["value"]))
            for copy in limits[key]["copies"]:
                text = native_tables.source(ROOT, copy["file"])
                expressions = [m[1] for m in constant.finditer(text) if re.search(copy["pattern"], m[0])]
                where = f"{copy['file']} differs from {source} {key}"
                self.assertEqual(len(expressions), 1, where)
                expression = re.sub(r"(?<=\d)ll\b", "", expressions[0])
                self.assertEqual(native_tables.byte_size(expression), expected, where)

    def test_saved_axes_and_layout_match_the_blueprint_bounds(self):
        defs = json.loads((ROOT / schemas.SCHEMA_REL).read_text(encoding="utf-8"))["$defs"]
        header = native_tables.source(ROOT, "src/core/blueprint/blueprint.h")
        chars = int(re.search(r"^inline constexpr std::size_t kCatalogChars = (\d+);", header, re.M)[1])
        self.assertEqual(defs["catalog_id"]["maxLength"], chars, "kCatalogChars")
        rank = int(re.search(r"^inline constexpr int kMaxRank = (\d+);", header, re.M)[1])
        # Positive axes count from zero. Negative axes count from the end.
        self.assertEqual((defs["axis"]["minimum"], defs["axis"]["maximum"]), (-rank, rank - 1), "kMaxRank")
        layout = native_tables.source(ROOT, "src/core/blueprint/validate_layout.cpp")
        floor = int(re.search(r"^constexpr std::int64_t kMinCells = (\d+);", layout, re.M)[1])
        self.assertEqual(defs["layout_leaf"]["properties"]["min"]["items"]["minimum"], floor, "kMinCells")

    def test_saved_choices_match_the_blueprint_name_tables(self):
        defs = json.loads((ROOT / schemas.SCHEMA_REL).read_text(encoding="utf-8"))["$defs"]
        ops = [defs[v["$ref"].split("/")[-1]]["properties"]["op"]["const"] for v in defs["transform"]["oneOf"]]
        header = native_tables.source(ROOT, "src/core/blueprint/blueprint.h")
        source = native_tables.source(ROOT, "src/core/blueprint/blueprint.cpp")
        _, panels = schemas.panel_records(defs)
        directions = defs["layout_split"]["properties"]["split"]["enum"]
        for name, enum, choices in (("kOps", "TransformOp", ops), ("kPrimitives", "Primitive", panels),
                                    ("kSplits", "SplitDirection", directions)):
            self.assertCountEqual(choices, native_tables.members(header, enum), enum)
            table = re.search(rf"^constexpr Name {name}\[\] = \{{(.*?)^\}};", source, re.M | re.S)[1]
            pairs = re.findall(rf'\{{"(\w+)",\s*static_cast<int>\({enum}::(\w+)\)\}}', table)
            self.assertCountEqual(pairs, [(key, key) for key in choices], f"blueprint.cpp {name}")
        control = native_tables.source(ROOT, "src/core/blueprint/control.h")
        self.assertCountEqual(defs["control"]["properties"]["kind"]["enum"], native_tables.members(control, "ControlKind"))

    def test_the_annotation_row_names_no_panel_kind_that_the_validator_refuses(self):
        rows = {row[0]: row[2].split(", ") for row in schemas.read("panel-arrays", ROOT).rows}
        self.assertIn("series", rows["annotation"])
        self.assertNotIn("table", rows["annotation"])
        self.assertNotIn("text", rows["annotation"])

    def test_frozen_panels_cover_the_schema_primitives_except_ui(self):
        schema = json.loads((ROOT / schemas.SCHEMA_REL).read_text(encoding="utf-8"))
        choices = schema["$defs"]["panel"]["oneOf"]
        kinds = [item["$ref"].split("panel_")[-1] for item in choices]
        # Custom UI panels use pinned pieces and have no stock panel piece.
        kinds.remove("ui")
        self.assertCountEqual([key for key, _ in schemas.read("frozen", ROOT).rows], kinds)

    def test_preset_address_changes_reach_both_tables(self):
        preset = dict(id="test", name="Test", local=False, base_url="https://example.org",
                      key="none", key_env=None)
        self.declare(schemas.PRESETS, {"presets": [preset]})
        self.assertEqual(schemas.read("providers", self.root).rows,
                         [("Test", "https://example.org", "None")])
        preset["base_url"] = None
        self.declare(schemas.PRESETS, {"presets": [preset]})
        self.assertEqual(schemas.read("providers", self.root).rows,
                         [("Test", "None", "None")])
        self.assertEqual(schemas.read("presets", self.root).rows,
                         [("test", "Test", "None", "None", "None")])

    def test_scope_keeps_the_commands_of_each_target_in_order(self):
        self.declare(schemas.SCOPES, {"targets": {
            "panel": {"reads": ["z.get", "a.get"], "edits": ["a.edit"]},
        }})
        self.assertEqual(schemas.read("scopes", self.root).rows,
                         [("panel", "z.get, a.get", "a.edit")])

    def test_fields_follow_the_required_list_and_nested_declarations(self):
        self.declare(schemas.SCHEMA_REL, {"$defs": {
            "record": {"properties": {
                "choice": {"enum": ["b", "a"]},
                "points": {"type": "array", "maxItems": 8, "items": {"$ref": "#/$defs/point"}},
                "pair": {"type": "object", "properties": {"x": {}, "y": {}}, "required": ["y"]},
            }, "required": ["points"]},
            "point": {"type": "integer", "minimum": 0, "maximum": 25},
        }})
        table = schemas.read("fields record", self.root)
        self.assertEqual(table.rows, [
            ("choice", "b, a", "No"),
            ("points", "Array (up to 8) of Integer (0 to 25)", "Yes"),
            ("pair", "{x?, y}", "No"),
        ])

    def test_scene_options_follow_the_nested_declaration_in_order(self):
        options = {"properties": {
            "up": {"enum": ["+z", "+y"]},
            "detail": {"type": "integer"},
            "axes": {"type": "boolean"},
        }}
        self.declare(schemas.SCHEMA_REL, {"$defs": {
            "panel_scene": {"properties": {"options": options}},
        }})
        self.assertEqual(schemas.read("scene-options", self.root).rows, [
            ("up", "+z, +y"), ("detail", "Integer"), ("axes", "Boolean"),
        ])

    def test_one_pass_keeps_the_source_byte_limit_distinct_from_string_length(self):
        self.declare(schemas.SCHEMA_REL, {"$defs": {
            "program_one_pass": {"required": ["id", "wgsl"], "properties": {
                "id": {"type": "string"},
                "title": {"type": "string"},
                "wgsl": {"type": "string", "minLength": 1, "maxLength": 100},
                "entry": {"type": "string"},
            }},
            "program_instance": {"properties": {"id": {}, "title": {}}},
        }})
        limits = self.root / "registry/limits.toml"
        limits.parent.mkdir()
        limits.write_text("[limit.program_source_max]\nvalue = 150\n", encoding="utf-8")
        self.assertEqual(schemas.read("one-pass", self.root).rows, [
            ("id", "String", "Yes"),
            ("wgsl", "String (1 to 100 characters), up to 150 bytes", "Yes"),
            ("entry", "String", "No"),
        ])

    def test_control_options_follow_exclusions_for_each_kind(self):
        self.declare(schemas.SCHEMA_REL, {"$defs": {"control": {
            "properties": {"kind": {"enum": ["dial"]},
                           "options": {"properties": {"step": {}, "label": {}}}},
            "allOf": [{
                "if": {"properties": {"kind": {"const": "dial"}}},
                "then": {"properties": {"bind": {"pattern": "^value$"},
                                        "options": {"properties": {"label": False}}}},
            }],
        }}})
        self.assertEqual(schemas.read("controls", self.root).rows, [("dial", "value", "step")])

    def test_patch_cannot_omit_a_panel_kind(self):
        self.declare(schemas.SCHEMA_REL, {"$defs": {
            "panel": {"oneOf": [{"$ref": "#/$defs/card"}]},
            "card": {"required": ["view"], "properties": {"view": {"const": "card"}}},
            "control": {"properties": {"kind": {"enum": ["switch"]}}},
        }})
        commands = self.root / schemas.COMMANDS
        commands.parent.mkdir()
        commands.write_text("""[[commands]]
name = "panel.patch"
args = '{"properties":{"patch":{"properties":{"view":{"enum":["other"]}}}}}'
""", encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "panel.patch"):
            schemas.read("taxonomies", self.root)

    def test_reference_paths_include_map_entries_and_array_elements(self):
        reference = {"$ref": "#/$defs/reference"}
        self.declare(schemas.SCHEMA_REL, {"$defs": {
            "reference": {"type": "object", "oneOf": [{"required": ["state"]}]},
            "value": {"anyOf": [{"type": "number"}, reference]},
            "nested": {"anyOf": [{"type": "array", "items": {"$ref": "#/$defs/nested"}}]},
            "series": {"type": "object", "properties": {
                "extension": {"$ref": "#/$defs/nested"},
                "points": {"items": {"$ref": "#/$defs/value"}},
                "fields": {"additionalProperties": reference},
                "id": {"type": "string"},
            }},
        }})
        self.assertEqual(schemas.read("places", self.root).rows, [("series", "points[], fields.*")])

"""Exercise the reference checker with changes to public declarations in memory."""

import json
import tempfile
import tomllib
import unittest
from pathlib import Path

from tools.docs import check_schema_reference as reference

ROOT = Path(__file__).resolve().parents[3]


class SchemaReferenceTests(unittest.TestCase):
    def setUp(self):
        self.schema = json.loads((ROOT / reference.SCHEMA_REL).read_text(encoding="utf-8"))

    def test_current_tables(self):
        reference.check(ROOT)

    def test_option_allowed_for_another_control(self):
        control = self.schema["$defs"]["control"]
        button = next(rule for rule in control["allOf"]
                      if rule["if"]["properties"]["kind"]["const"] == "button")
        del button["then"]["properties"]["options"]["properties"]["speed"]
        with self.assertRaisesRegex(ValueError, "Controls.*speed"):
            reference.check_controls(ROOT, control)

    def test_optional_entity_field_becomes_required(self):
        self.schema["$defs"]["entity"]["required"].append("pose")
        with self.assertRaisesRegex(ValueError, "Entity Table.*pose"):
            reference.check_blueprint(ROOT, self.schema)

    def test_new_output_kind_is_missing_from_programs(self):
        self.schema["$defs"]["program_output"]["properties"]["kind"]["enum"].append("sample")
        limits = tomllib.loads((ROOT / "registry/limits.toml").read_text(encoding="utf-8"))["limit"]
        with self.assertRaisesRegex(ValueError, "Programs.*sample"):
            reference.check_program(ROOT, self.schema["$defs"], limits)

    def test_changed_catalog_prefix(self):
        defs = self.schema["$defs"]
        catalog = defs["catalog_id"]
        catalog["pattern"] = catalog["pattern"].replace("tensor", "array")
        with self.assertRaisesRegex(ValueError, "Graph Nodes and Pins.*array"):
            reference.check_graph(ROOT, defs)

    def test_same_presets_with_exchanged_addresses(self):
        presets = json.loads((ROOT / reference.PRESETS).read_text(encoding="utf-8"))["presets"]
        first, second, *_ = [row for row in presets if row["local"]]
        first["base_url"], second["base_url"] = second["base_url"], first["base_url"]
        with self.assertRaisesRegex(ValueError, "Presets"):
            reference.check_presets(ROOT, presets)

    def test_declared_read_moves_to_another_target(self):
        targets = json.loads((ROOT / reference.SCOPES).read_text(encoding="utf-8"))["targets"]
        targets["panel"]["reads"].append(targets["selection"]["reads"].pop())
        with self.assertRaisesRegex(ValueError, "Tool Scope"):
            reference.check_scopes(ROOT, targets)

    def test_optional_field_becomes_mandatory(self):
        source = (ROOT / reference.UI_DEFS_REL).read_text(encoding="utf-8")
        changed = source.replace("order: number?", "order: number")
        with self.assertRaisesRegex(ValueError, "AreaOpts"):
            reference.check_records(ROOT, changed)

    def test_duplicate_field_with_correct_examples_elsewhere(self):
        page = Path("docs/builder/controls.md")
        text = (ROOT / page).read_text(encoding="utf-8")
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / page).parent.mkdir(parents=True)
            (root / page).write_text(text.replace("| `button` |", "| `slider` |", 1), encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "Control Kinds.*repeated slider"):
                reference.Table(root, "builder/controls", "Control Kinds", "Kind").index()

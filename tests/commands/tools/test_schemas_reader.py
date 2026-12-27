"""Check the source declarations behind schema tables in a temporary tree."""

import json
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.readers import schemas


class SchemaTables(unittest.TestCase):
    def setUp(self):
        directory = TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)

    def declare(self, path, data):
        source = self.root / path
        source.parent.mkdir(parents=True, exist_ok=True)
        source.write_text(json.dumps(data), encoding="utf-8")

    def test_preset_address_changes_reach_both_tables(self):
        preset = dict(id="test", name="Test", local=False, base_url="https://example.org",
                      key="none", key_env=None)
        self.declare(schemas.PRESETS, {"presets": [preset]})
        self.assertEqual(schemas.read("providers", self.root).rows,
                         [("Test", "https://example.org", "None")])
        preset["base_url"] = None
        self.declare(schemas.PRESETS, {"presets": [preset]})
        self.assertEqual(schemas.read("providers", self.root).rows,
                         [("Test", "Custom", "None")])
        self.assertEqual(schemas.read("presets", self.root).rows,
                         [("test", "Test", "Custom", "None", "None")])

    def test_scope_keeps_the_commands_of_each_target_in_order(self):
        self.declare(schemas.SCOPES, {"targets": {
            "widget": {"reads": ["z.get", "a.get"], "edits": ["a.edit"]},
        }})
        self.assertEqual(schemas.read("scopes", self.root).rows,
                         [("widget", "z.get, a.get", "a.edit")])

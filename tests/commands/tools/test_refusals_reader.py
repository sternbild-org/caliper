"""Refusal code examples must resolve to active registry entries."""

import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.readers import refusals


class RefusalsReader(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.codes = self.root / "registry/codes.toml"
        self.codes.parent.mkdir()
        self.codes.write_text("""
schema_version = 1
[prefixes.demo]
title = "Demo Files"
summary = "File errors."
source = "demo.cpp"
status = "active"
copies = []

[entries."demo.missing"]
summary = "No file exists."
source = "demo.cpp"
status = "active"
copies = [{file = "demo.cpp", pattern = "kMissing"}]

[entries."demo.empty"]
summary = "The file is empty."
source = "demo.cpp"
status = "active"
copies = [{file = "demo.cpp", pattern = "kEmpty"}]

[entries."demo.old"]
summary = "No file exists."
source = "demo.cpp"
status = "retired"
replaced_by = "demo.missing"
copies = []
""", encoding="utf-8")

    def test_selected_codes_follow_registry_order_and_current_summaries(self):
        table = refusals.read("demo.empty demo.missing", self.root)
        self.assertEqual(table.columns, ("Code", "Registry Summary"))
        self.assertEqual(table.rows, [("demo.missing", "No file exists."),
                                      ("demo.empty", "The file is empty.")])
        text = self.codes.read_text(encoding="utf-8")
        self.codes.write_text(text.replace("The file is empty.", "No data."), encoding="utf-8")
        self.assertEqual(refusals.read("demo.empty", self.root).rows, [("demo.empty", "No data.")])

    def test_a_retired_or_unknown_identifier_cannot_disappear_from_a_selection(self):
        for code in ("demo.old", "demo.unknown"):
            with self.subTest(code=code), self.assertRaises(ValueError):
                refusals.read(f"demo.missing {code}", self.root)

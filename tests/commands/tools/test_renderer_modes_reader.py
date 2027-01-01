"""The renderer table uses only the module declaration in the selected checkout."""

import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.bound_tables import read_table


class RendererModesReader(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.source = self.root / "sdk/js/element.ts"
        self.source.parent.mkdir(parents=True)

    def test_mode_order_and_default_follow_the_literal_members(self):
        self.source.write_text("""
import type { View } from './view.js';
// const enum RendererMode { Default = 'old' }
const enum RendererMode {
  Native = 'native',
  Default = 'choose',
}
""", encoding="utf-8")
        table = read_table("browser renderer", self.root)
        self.assertEqual(table.rows, [("`native`",), ("`choose` (default)",)])

    def test_local_or_computed_modes_cannot_supply_the_table(self):
        for text in (
            "function view() {\nconst enum RendererMode { Default = 'local' }\n}",
            "const enum RendererMode { Default = 'choose', Other = getMode() }",
        ):
            with self.subTest(text=text):
                self.source.write_text(text, encoding="utf-8")
                with self.assertRaisesRegex(ValueError, "RendererMode"):
                    read_table("browser renderer", self.root)

    def test_attribute_names_follow_the_literal_list_in_order(self):
        self.source.write_text("""
import { toggle } from './base.js';
const OBSERVED_ATTRIBUTES = ['height', 'wasm-base', 'src'] as const;
""", encoding="utf-8")
        table = read_table("browser attributes element", self.root)
        self.assertEqual(table.rows, [("height",), ("wasm-base",), ("src",)])

    def test_local_or_computed_attributes_cannot_supply_the_table(self):
        for text in (
            "function view() { const OBSERVED_ATTRIBUTES = ['local'] as const; }",
            "const OBSERVED_ATTRIBUTES = ['src', getName()] as const;",
        ):
            with self.subTest(text=text):
                self.source.write_text(text, encoding="utf-8")
                with self.assertRaisesRegex(ValueError, "OBSERVED_ATTRIBUTES"):
                    read_table("browser attributes element", self.root)

"""Check the links that each guide selects from the navigation files."""

import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.readers import navigation


class NavigationReader(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def nav(self, folder, entries):
        directory = self.root / "docs" / folder
        directory.mkdir(parents=True, exist_ok=True)
        (directory / ".nav.yml").write_text("nav:\n" + entries, encoding="utf-8")

    def test_entry_points_include_the_examples_and_instrument_contract(self):
        self.nav("", """
  - Overview: index.md
  - Introduction:
      - Start: introduction/start.md
  - Caliper Py: library
  - Examples: samples
  - Instruments: instruments
  - Builder: builder
""")
        self.nav("library", "  - index.md")
        self.nav("samples", """
  - index.md
  - Demo: demo.md
  - glob: "*.md"
    ignore_no_matches: true
""")
        self.nav("instruments", """
  - Examples:
      - Counter: counter.md
  - Guides:
      - Setup: setup.md
  - Reference:
      - Instrument ABI: contract.md
      - Manifest: manifest.md
""")
        table = navigation.read("entry-points", self.root)
        self.assertEqual(table.columns, ("Page",))
        self.assertEqual(table.rows, [
            ("[Start](introduction/start.md)",),
            ("[Caliper Py](library/index.md)",),
            ("[Demo](samples/demo.md)",),
            ("[Counter](instruments/counter.md)",),
            ("[Instrument ABI](instruments/contract.md)",),
        ])

    def test_map_links_are_relative_to_the_introduction_in_navigation_order(self):
        self.nav("", """
  - Introduction:
      - Installation: introduction/install.md
      - First Look: introduction/demo.md
      - Design: introduction/design.md
  - Tools: tools
  - Examples: examples
  - Roadmap: roadmap
""")
        self.nav("tools", "  - Overview: index.md")
        self.nav("examples", "  - index.md")
        self.nav("roadmap", "  - direction.md\n  - plan.md")
        table = navigation.read("documentation-map", self.root)
        self.assertEqual(table.columns, ("Section",))
        self.assertEqual(table.rows, [
            ("[First Look](demo.md)",),
            ("[Design](design.md)",),
            ("[Tools](../tools/index.md)",),
            ("[Examples](../examples/index.md)",),
            ("[Roadmap](../roadmap/plan.md)",),
        ])

    def test_a_folder_must_declare_its_index(self):
        self.nav("", "  - Guides: guides")
        self.nav("guides", "  - setup.md")
        with self.assertRaisesRegex(ValueError, "guides.*index.md"):
            navigation.read("documentation-map", self.root)

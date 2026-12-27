"""Exercise registry projections with declarations in a temporary tree."""

import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.readers import registry


class RegistryTables(unittest.TestCase):
    def setUp(self):
        directory = TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        (self.root / "registry").mkdir()

    def declare(self, name, text):
        (self.root / "registry" / f"{name}.toml").write_text(text, encoding="utf-8")

    def test_codes_follow_active_declarations_in_source_order(self):
        self.declare("codes", """
            [entries."draw.z"]
            source = "draw.h"
            status = "active"
            summary = "Missing input."
            [entries."draw.removed"]
            status = "retired"
            [entries."drawing.other"]
            source = "draw.h"
            status = "active"
            [entries."draw.a"]
            source = "draw.h"
            status = "active"
            summary = "Invalid output."
        """)
        table = registry.read("codes draw draw.h", self.root)
        self.assertEqual(table.rows, [("draw.z", "Missing input."), ("draw.a", "Invalid output.")])
        self.assertEqual(table.code, {"Code"})

    def test_limit_changes_reach_the_next_read(self):
        for value in (17, 31):
            self.declare("limits", f"""
                [limit.sample_count]
                status = "active"
                summary = "Samples per draw."
                value = {value}
            """)
            table = registry.read("limits sample", self.root)
            self.assertEqual(table.rows, [("Samples per draw.", str(value))])

    def test_missing_family_cannot_erase_a_table(self):
        self.declare("env", "[entries]")
        with self.assertRaises(ValueError):
            registry.read("env EXAMPLE", self.root)

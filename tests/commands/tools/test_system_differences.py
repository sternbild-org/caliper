"""Exercise system differences with CTest names from two full builds."""

import tempfile
import unittest
from pathlib import Path

from tools.registry import registry


class SystemDifferencesTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        (self.root / "registry").mkdir()

    def load(self, row):
        path = self.root / "registry/system_differences.toml"
        path.write_text("schema_version = 1\n" + row, encoding="utf-8")
        return registry.load_registry(self.root, "system_differences")

    row = """[[difference]]
behavior = "Image acquisition"
mac = "Request a drawable."
linux = "Acquire an image."
reason = "The two graphics interfaces use different requests."
tests = ["acquire"]
"""

    def test_a_blank_description_or_test_name_fails(self):
        for value in ("Image acquisition", "Request a drawable.", "Acquire an image.",
                      "The two graphics interfaces use different requests.", "acquire"):
            with self.subTest(value=value), self.assertRaisesRegex(ValueError, "nonempty"):
                self.load(self.row.replace(f'"{value}"', '" "'))

    def test_an_unknown_field_fails(self):
        with self.assertRaisesRegex(ValueError, "extra"):
            self.load(self.row + 'extra = "unused"\n')

    def test_an_empty_test_list_fails(self):
        with self.assertRaisesRegex(ValueError, "nonempty"):
            self.load(self.row.replace('["acquire"]', '[]'))

"""A missing Snippets section must identify the fence that reads it."""

import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.bound_examples import scan


class ExampleSections(unittest.TestCase):
    def test_missing_section_names_the_page_and_opening_fence(self):
        with TemporaryDirectory() as folder:
            root = Path(folder)
            source = root / "tests/test_sample.py"
            source.parent.mkdir()
            source.write_text("# --8<-- [start:setup]\nx = 1\n# --8<-- [end:setup]\n")
            page = 'Example\n\n```python\n--8<-- "tests/test_sample.py:setup"\n--8<-- "tests/test_sample.py:result"\n```'
            with self.assertRaisesRegex(ValueError, "docs/sample.md:3: python included.*result"):
                list(scan(root, [("docs/sample.md", page)], {}))

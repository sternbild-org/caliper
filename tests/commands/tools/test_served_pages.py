"""Check the Markdown files that Caliper MCP serves."""

import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from pymdownx.snippets import SnippetMissingError

from tools.docs.served_pages import snippets, write_pages

ROOT = Path(__file__).resolve().parents[3]


class ServedPages(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.output = self.root / "generated"
        self.page = self.root / "docs/guide/page.md"
        self.page.parent.mkdir(parents=True)
        (self.root / "mkdocs.yml").write_bytes((ROOT / "mkdocs.yml").read_bytes())

    def test_plain_page_keeps_every_byte(self):
        original = "# Guide\r\n\tΔ  \n\r\nLast line".encode()
        self.page.write_bytes(original)
        write_pages(self.root, self.output)
        self.assertEqual((self.output / "guide/page.md").read_bytes(), original)

    def test_section_replaces_only_the_include(self):
        (self.root / "example.py").write_text(
            "other()\n# --8<-- [start:example]\n    show()\n# --8<-- [end:example]\n"
        )
        self.page.write_bytes(b'Before  \r\n--8<-- "example.py:example"\nAfter\t')
        write_pages(self.root, self.output)
        self.assertEqual((self.output / "guide/page.md").read_bytes(), b"Before  \r\nshow()\nAfter\t")

    def test_missing_example_fails_the_build(self):
        self.page.write_text('--8<-- "absent.py"')
        with self.assertRaises(SnippetMissingError):
            write_pages(self.root, self.output)

    def test_repository_pages_have_no_remaining_includes(self):
        write_pages(ROOT, self.output)
        parser = snippets(ROOT)
        for source in (ROOT / "docs").rglob("*.md"):
            page = self.output / source.relative_to(ROOT / "docs")
            lines = page.read_text(encoding="utf-8").split("\n")
            self.assertFalse(any(parser.get_syntax_mask(lines, is_section=True)), source)

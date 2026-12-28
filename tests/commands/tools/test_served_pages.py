"""Check the Markdown files that Caliper MCP serves."""

import os
import unittest
from contextlib import chdir
from pathlib import Path
from tempfile import TemporaryDirectory

from markdown import Markdown
from mkdocs.utils.yaml import yaml_load

from tools.docs.served_pages import write_pages

ROOT = Path(__file__).resolve().parents[3]


class ServedPages(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.output = self.root / "generated"
        self.page = self.root / "docs/guide/page.md"
        self.page.parent.mkdir(parents=True)

    def test_plain_page_keeps_every_byte(self):
        original = "# Guide\r\n\tΔ  \n\r\nLast line".encode()
        self.page.write_bytes(original)
        write_pages(self.root, self.output)
        self.assertEqual((self.output / "guide/page.md").read_bytes(), original)

    def test_unchanged_tree_keeps_files_and_stamp(self):
        self.page.write_text('--8<-- "example.py"\n')
        (self.root / "example.py").write_text("show()\n")
        self.page.with_name("icon.png").write_bytes(b"icon")
        write_pages(self.root, self.output)

        stamp = self.output.with_suffix(".stamp")
        stamp.touch()
        files = [self.output / "guide/page.md", self.output / "guide/icon.png", stamp]
        # Use the epoch to detect a rewrite even on a coarse file system clock.
        for file in files:
            os.utime(file, (0, 0))
        before = [file.stat().st_mtime_ns for file in files]
        write_pages(self.root, self.output)
        self.assertEqual([file.stat().st_mtime_ns for file in files], before)

    def test_removed_page_leaves_no_stale_folder(self):
        self.page.write_text("# Guide\n")
        write_pages(self.root, self.output)
        stamp = self.output.with_suffix(".stamp")
        stamp.touch()
        os.utime(stamp, (0, 0))
        before = stamp.stat().st_mtime_ns
        self.page.unlink()
        self.page.parent.rmdir()
        write_pages(self.root, self.output)
        self.assertFalse((self.output / "guide").exists())
        self.assertNotEqual(stamp.stat().st_mtime_ns, before)

    def test_section_replaces_only_the_include(self):
        (self.root / "example.py").write_text(
            "other()\n# --8<-- [start:example]\n    show()\n# --8<-- [end:example]\n"
        )
        self.page.write_bytes(b'Before  \r\n  --8<-- "example.py:example"\nAfter\t')
        write_pages(self.root, self.output)
        self.assertEqual((self.output / "guide/page.md").read_bytes(), b"Before  \r\n  show()\nAfter\t")

    def test_invalid_includes_identify_the_page_and_line(self):
        (self.root / "example.py").write_text("show()\n")
        for line in ('--8<-- "absent.py"', '--8<-- "example.py:missing"', '--8<-- "example.py:1:2"', '--8<--'):
            with self.subTest(line=line):
                self.page.write_text(f"# Guide\n{line}\n")
                with self.assertRaisesRegex(ValueError, r"guide/page\.md:2:"):
                    write_pages(self.root, self.output)

    def test_repository_pages_match_the_site_snippets(self):
        # The site resolves relative base paths from the repository root.
        with chdir(ROOT), Path("mkdocs.yml").open("rb") as config:
            extensions = yaml_load(config)["markdown_extensions"]
            name = "pymdownx.snippets"
            settings = next(entry for entry in extensions if isinstance(entry, dict) and name in entry)
            parser = Markdown(extensions=[name], extension_configs=settings).preprocessors["snippet"]

        write_pages(ROOT, self.output)
        for source in (ROOT / "docs").rglob("*.md"):
            page = source.relative_to(ROOT / "docs")
            with self.subTest(page=page):
                lines = source.read_bytes().decode("utf-8").split("\n")
                expected = "\n".join(parser.run(lines)).encode("utf-8")
                actual = (self.output / page).read_bytes()
                self.assertEqual(actual, expected)
                self.assertFalse(any(parser.get_syntax_mask(actual.decode("utf-8").split("\n"))))

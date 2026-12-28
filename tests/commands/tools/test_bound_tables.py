"""Examples of the Markdown that the docs check accepts and refuses."""

import io
import subprocess
import sys
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
from unittest.mock import patch

from tools.docs import bound_tables
from tools.docs.readers import Table
from tools.registry import registry

PLAIN = "Kind | Value\n--- | ---\none | 1\n"
GENERATED = "| Kind | Value |\n|---|---|\n| `a|b` | &lt;one&gt; |\n"
CHECKED = "| Kind | Note | Value |\n|---|---|---|\n| `a|b` | A `|` in prose. | &lt;one&gt; |\n"


def block(state, body, key="sample kinds"):
    return f"<!-- BEGIN {state} {key} -->\n{body}<!-- END {state} {key} -->\n"


class BoundTables(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()  # the tool resolves its root, and the temporary folder of macOS is a link
        self.page = self.root / "docs/example.md"
        self.page.parent.mkdir()
        self.page.write_text(PLAIN)
        subprocess.run(["git", "init", "-q"], cwd=self.root, check=True)
        subprocess.run(["git", "add", "docs"], cwd=self.root, check=True)
        subprocess.run(
            ["git", "-c", "user.name=Fixture", "-c", "user.email=fixture.invalid", "commit", "-qm", "Base"],
            cwd=self.root, check=True,
        )

        def read(name, root):
            self.assertEqual((name, root), ("kinds", self.root))
            return Table(("Kind", "Value"), [("a|b", "<one>")], ["types.h"], code={"Kind"})

        self.enterContext(patch.dict(sys.modules, {"tools.docs.readers.sample": SimpleNamespace(read=read)}))

    def run_tool(self, text, *, write=False, status=0):
        self.page.write_text(text)
        output = io.StringIO()
        with redirect_stdout(output), redirect_stderr(output):
            result = bound_tables.main(["--root", str(self.root), "--write" if write else "--check", "--base", "HEAD"])
        self.assertEqual(result, status, output.getvalue())
        if not write:
            self.assertEqual(self.page.read_text(), text)
        return output.getvalue()

    def test_write_fills_only_the_generated_block(self):
        checked = block("checked", CHECKED)
        self.run_tool(block("generated", "") + checked, write=True)
        self.assertEqual(self.page.read_text(), block("generated", GENERATED) + checked)
        self.run_tool(self.page.read_text())

    def test_difference_names_the_cell_and_its_source(self):
        for state, body in [("generated", GENERATED), ("checked", CHECKED)]:
            with self.subTest(state=state):
                report = self.run_tool(block(state, body.replace("&lt;one&gt;", "other")), status=1)
                for part in ("docs/example.md", "sample kinds", "row 1", "Value", "other", "&lt;one&gt;", "types.h"):
                    self.assertIn(part, report)

    def test_check_requires_each_fact_column_and_the_same_rows(self):
        for body in (CHECKED.replace("Kind", "Kindness"), CHECKED.rsplit("\n", 2)[0] + "\n",
                     CHECKED + "| `more` | Text | 2 |\n"):
            with self.subTest(body=body):
                self.run_tool(block("checked", body), status=1)

    def test_checked_prose_stays_with_the_author(self):
        text = block("checked", CHECKED.replace("A `|` in prose.", "A new description."))
        self.run_tool(text, write=True)
        self.assertEqual(self.page.read_text(), text)

    def test_check_accepts_a_checked_table_with_crlf_and_preserves_the_page(self):
        page = block("checked", CHECKED).replace("\n", "\r\n").encode()
        self.page.write_bytes(page)
        self.assertEqual(bound_tables.main(["--root", str(self.root), "--check", "--base", "HEAD"]), 0)
        self.assertEqual(self.page.read_bytes(), page)

    def test_registry_ownership_includes_the_page(self):
        target = next(t for h in registry.HANDLERS.values() for t in h.block_targets if t.rel.endswith(".md"))
        text = f"{target.begin}\n{PLAIN}{target.end}\n"
        self.assertIn("owner", self.run_tool(text, status=1))
        self.page.unlink()
        self.page = self.root / target.rel
        self.page.parent.mkdir(exist_ok=True)
        self.run_tool(text, write=True)
        self.assertEqual(self.page.read_text(), text)

    def test_invalid_markers_do_not_hide_tables(self):
        for text in (block("checked", CHECKED, "unknown kinds"), block("generated", block("checked", CHECKED)),
                     block("generated", GENERATED).replace("END generated", "END checked"),
                     "<!-- BEGIN checked sample kinds -->\n" + CHECKED, "<!-- by hand:  -->\n" + PLAIN):
            with self.subTest(text=text):
                self.run_tool(text, status=1)

    def test_count_excludes_examples_and_distinguishes_the_four_states(self):
        text = ("~~~~md\n" + block("generated", PLAIN, "unknown kinds") + "~~~~\n\n"
                + block("generated", GENERATED) + block("checked", CHECKED)
                + "<!-- by hand: A comparison of alternatives. -->\n" + PLAIN + "\n" + PLAIN)
        report = self.run_tool(text)
        for state in ("generated", "checked", "by hand", "no marker"):
            self.assertIn(f"{state}: 1", report)

    def test_generated_pages_do_not_add_unmarked_tables(self):
        for prefix in ("<!-- Generated by a tool. -->", "::: caliper.example", "<!-- c-api example.h -->"):
            with self.subTest(prefix=prefix):
                self.assertIn("generated: 2", self.run_tool(prefix + "\n\n" + PLAIN + "\n" + PLAIN))

    def test_only_growth_across_the_tree_fails(self):
        self.page.rename(self.root / "docs/moved.md")
        self.run_tool("")
        self.assertIn("no marker", self.run_tool(PLAIN, status=1))

"""Exercise the documentation check on local Git history and commit trailers.

Each case owns its temporary repository. Git errors fail the case.
"""

import unittest
from contextlib import chdir, redirect_stdout
from io import StringIO
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.boundaries.git_base import git
from tools.docs import check_doc_changes as check


class DocumentationChanges(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        git(self.root, "init", "-q")
        (self.root / "src").mkdir()
        (self.root / "docs").mkdir()
        self.source = self.root / "src/item.py"
        self.source.write_text("value = 1\n")
        self.page = self.root / "docs/guide.md"
        self.page.write_text("See `src/item.py:1` and `src/`.\n")
        self.base = self.commit()

    def commit(self, message="Fixture"):
        git(self.root, "add", ".")
        git(self.root, "-c", "user.name=Fixture", "-c", "user.email=", "-c", "commit.gpgsign=false",
            "commit", "--allow-empty", "-qm", message)
        return git(self.root, "rev-parse", "HEAD").decode().strip()

    def test_unrelated_page_does_not_cover_a_change_on_the_pull_request_branch(self):
        self.page.write_text("Upstream edit.\n")
        upstream = self.commit()
        git(self.root, "checkout", "-q", "--detach", self.base)
        self.source.write_text("value = 2\n")
        (self.root / "docs/other.md").write_text("Unrelated.\n")
        self.commit()
        output = StringIO()
        with chdir(self.root), redirect_stdout(output):
            self.assertEqual(check.main(["--base", upstream]), 1)
        self.assertIn("docs/guide.md:1: src/item.py", output.getvalue())
        self.assertIn("Docs-Unchanged: <reason>", output.getvalue())

    def test_event_head_excludes_later_page_changes_and_trailers(self):
        self.source.write_text("value = 2\n")
        head = self.commit()
        self.page.write_text("Revised guide.\n")
        self.commit("Later revision\n\nDocs-Unchanged: The interface stays the same.")
        with chdir(self.root), redirect_stdout(StringIO()):
            self.assertEqual(check.main(["--base", self.base, "--head", head]), 1)

    def test_only_a_trailer_after_the_base_can_supply_the_reason(self):
        reason = "Docs-Unchanged: Only the fixture value changed."
        base = self.commit(f"Earlier change\n\n{reason}")
        self.source.write_text("value = 2\n")
        self.commit(f"Example\n\n{reason}\n\nThis line follows the example.")
        with chdir(self.root), redirect_stdout(StringIO()):
            self.assertEqual(check.main(["--base", base]), 1)
            self.commit("Incomplete\n\nDocs-Unchanged: <reason>\nDocs-Unchanged:")
            self.assertEqual(check.main(["--base", base]), 1)
            self.commit(f"Explain the change\n\n{reason}")
            self.assertEqual(check.main(["--base", base]), 0)

    def test_reasons_in_earlier_commits_remain_valid_at_the_head(self):
        self.source.write_text("value = 2\n")
        self.commit("Change the fixture\n\nDocs-Unchanged: The file format stays the same.")
        self.commit("Explain the test\n\nDocs-Unchanged: The example still applies.")
        self.commit("Finish the change")
        with chdir(self.root), redirect_stdout(StringIO()):
            self.assertEqual(check.main(["--base", self.base]), 0)

    def test_each_file_has_its_own_page_and_line_numbers(self):
        other = self.root / "src/other.py"
        other.touch()
        (self.root / "docs/second.md").write_text(
            "---\ntitle: Example\n---\n`src/item.py#value` and `src/other.py`\n"
            "~~~\n`src/item.py`\n~~~\n`src/other.py:2`\n"
        )
        base = self.commit()
        self.source.write_text("value = 2\n")
        other.write_text("other = 2\n")
        result = check.impact(self.root, base, self.commit())
        self.assertEqual(result.locations, {
            ("src/item.py", "docs/guide.md", 1),
            ("src/item.py", "docs/second.md", 4),
            ("src/other.py", "docs/second.md", 4),
            ("src/other.py", "docs/second.md", 8),
        })

    def test_deleted_file_still_needs_a_reason(self):
        self.source.unlink()
        self.assertTrue(check.impact(self.root, self.base, self.commit()).requires_reason)

    def test_rename_keeps_both_names_and_the_original_page(self):
        self.source.rename(self.root / "src/new.py")
        (self.root / "docs/new.md").write_text("See `src/new.py#value`.\n")
        result = check.impact(self.root, self.base, self.commit())
        self.assertEqual(result.files, {"src/item.py", "src/new.py"})
        self.assertEqual(result.pages, {"docs/guide.md", "docs/new.md"})
        self.assertFalse(result.requires_reason)

    def test_rename_without_a_page_change_needs_a_reason(self):
        self.source.rename(self.root / "src/new.py")
        self.assertTrue(check.impact(self.root, self.base, self.commit()).requires_reason)

    def test_page_rename_or_removal_counts_as_a_page_change(self):
        self.source.rename(self.root / "src/new.py")
        self.page.rename(self.root / "docs/moved.md")
        moved = check.impact(self.root, self.base, self.commit())
        self.assertEqual(moved.updated, {"docs/guide.md", "docs/moved.md"})
        (self.root / "docs/moved.md").unlink()
        self.assertEqual(check.impact(self.root, self.base, self.commit()).updated, {"docs/guide.md"})

    def test_directory_examples_and_root_pages_do_not_name_a_file(self):
        (self.root / "src/other.py").touch()
        self.page.write_text(
            "`src/`\n````markdown\n```\n`src/other.py`\n```\n````\n"
            "    ~~~text\n    `src/other.py`\n    ~~~\n"
        )
        (self.root / "README.md").write_text("`src/other.py`")
        self.assertFalse(check.impact(self.root, self.base, self.commit()).files)

    def test_navigation_and_unchecked_paths_do_not_trigger_a_review(self):
        (self.root / "docs/other.md").write_text("Other page.\n")
        (self.root / "package.json").write_text("{}\n")
        self.page.write_text("[Other](other.md) and `package.json`\n")
        self.assertFalse(check.impact(self.root, self.base, self.commit()).files)


class DocumentationReason(unittest.TestCase):
    def test_trailer_value_explains_the_change(self):
        self.assertTrue(check.has_reason("  The file format stays the same.  "))

    def test_empty_and_placeholder_trailer_values(self):
        for value in ("", " \t", " <reason> ", "<!-- explain -->", "(state why below)", "[ ]"):
            with self.subTest(value=value):
                self.assertFalse(check.has_reason(value))

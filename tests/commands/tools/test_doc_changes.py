"""Exercise the documentation check on local Git history and pull request events.

Each case owns its temporary repository. Git errors fail the case.
"""

import json
import os
import unittest
from contextlib import chdir, redirect_stdout
from io import StringIO
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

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

    def commit(self):
        git(self.root, "add", ".")
        git(self.root, "-c", "user.name=Fixture", "-c", "user.email=", "-c", "commit.gpgsign=false",
            "commit", "-qm", "Fixture")
        return git(self.root, "rev-parse", "HEAD").decode().strip()

    def test_unrelated_page_does_not_cover_a_change_on_the_pull_request_branch(self):
        self.page.write_text("Upstream edit.\n")
        upstream = self.commit()
        git(self.root, "checkout", "-q", "--detach", self.base)
        self.source.write_text("value = 2\n")
        (self.root / "docs/other.md").write_text("Unrelated.\n")
        head = self.commit()
        git(self.root, "checkout", "-q", upstream)
        event = self.root / "event.json"
        request = {"base": {"sha": upstream}, "head": {"sha": head}, "body": None}
        output = StringIO()
        with chdir(self.root), patch.dict(os.environ, GITHUB_EVENT_PATH=str(event)), redirect_stdout(output):
            event.write_text(json.dumps({"pull_request": request}))
            self.assertEqual(check.main(), 1)
            self.assertIn("docs/guide.md:1: src/item.py", output.getvalue())
            request["body"] = "## Documentation\n\nNo documentation page changes: Only the fixture value changed."
            event.write_text(json.dumps({"pull_request": request}))
            self.assertEqual(check.main(), 0)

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
        self.page.write_text("`src/`\n```\n`src/other.py`\n```\n")
        (self.root / "README.md").write_text("`src/other.py`")
        self.assertFalse(check.impact(self.root, self.base, self.commit()).files)

    def test_navigation_and_unchecked_paths_do_not_trigger_a_review(self):
        (self.root / "docs/other.md").write_text("Other page.\n")
        (self.root / "package.json").write_text("{}\n")
        self.page.write_text("[Other](other.md) and `package.json`\n")
        self.assertFalse(check.impact(self.root, self.base, self.commit()).files)


class DocumentationReason(unittest.TestCase):
    def test_one_visible_reason_in_the_description(self):
        reason = "No documentation page changes: The file format stays the same."
        for body in (reason, f"## Documentation\n\n{reason}\n", f"<!--\n{reason}\n-->\r\n{reason}\r\n"):
            with self.subTest(body=body):
                self.assertTrue(check.has_reason(body))

    def test_missing_or_incomplete_reason(self):
        label = "No documentation page changes: "
        for body in (
            None, "", label, label + "  ", label + "\nNext line", label + "<reason>",
            label + "<!-- explain -->", label + "(state why below)", label + "[ ]",
            "- [x] No documentation page changes (state why below).",
        ):
            with self.subTest(body=body):
                self.assertFalse(check.has_reason(body))

    def test_examples_comments_and_duplicates_do_not_supply_a_reason(self):
        reason = "No documentation page changes: The file format stays the same."
        for body in (
            f"<!--\n{reason}\n-->", f"```text\n{reason}\n```", f"~~~\n{reason}\n~~~",
            f"````markdown\n```\n{reason}\n```\n````", "    " + reason,
            "- [ ] " + reason, "> " + reason, reason + "\n" + reason,
        ):
            with self.subTest(body=body):
                self.assertFalse(check.has_reason(body))

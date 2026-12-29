"""The report ties each pair to one changed line on the proposed revision."""

import io
import unittest
from contextlib import redirect_stdout

from tools.ci.repeated_code import changed_lines, report


class RepeatedCodeTest(unittest.TestCase):
    def render(self, diff, files=12):
        pair = {"lines": 6, "firstFile": {"name": "src/a.cpp", "start": 3, "end": 8},
                "secondFile": {"name": "tests/b, c.cpp", "start": 11, "end": 16}}
        result = {"statistics": {"total": {"sources": files}}, "duplicates": [pair]}
        summary = io.StringIO()
        with redirect_stdout(io.StringIO()) as notices:
            report(result, changed_lines(diff), "repo/blob/head", summary)
        return summary.getvalue(), notices.getvalue()

    def test_last_line_of_second_copy_links_both_ranges(self):
        summary, notices = self.render(b"+++ tests/b, c.cpp\t\n@@ -16 +16 @@\n")
        self.assertIn("repo/blob/head/src/a.cpp#L3-L8", summary)
        self.assertIn("repo/blob/head/tests/b%2C%20c.cpp#L11-L16", summary)
        self.assertIn("6 lines", summary)
        self.assertIn("::notice file=tests/b%2C c.cpp,line=16::", notices)

    def test_two_added_copies_give_one_notice(self):
        _, notices = self.render(b"+++ src/a.cpp\n@@ -0,0 +1,9 @@\n+++ tests/b, c.cpp\t\n@@ -0,0 +1,17 @@\n")
        self.assertEqual(notices.count("::notice "), 1)
        self.assertIn("line=3::", notices)

    def test_deletion_and_adjacent_edit_leave_the_pair_out(self):
        summary, notices = self.render(b"+++ src/a.cpp\n@@ -5,2 +4,0 @@\n@@ -11 +9 @@\n")
        self.assertIn("12 files", summary)
        self.assertEqual(notices, "")

    def test_empty_scan_fails(self):
        with self.assertRaises(ValueError):
            self.render(b"", files=0)

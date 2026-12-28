"""Tests of the issue links that connect the plan to the project board."""

import unittest

from tools.docs.check_plan_issues import check


class PlanIssuesTest(unittest.TestCase):
    def test_missing_entry_link(self):
        plan = """\
| Entry | Issue |
|---|---|
| [Watch](#watch) | ISSUE-watch |
"""
        self.assertIn("plan.md:3:", check(plan)[0])

    def test_entries_need_issue_column(self):
        plan = "Entry | Estimate\n--- | ---\nWatch | 1 week"
        self.assertIn("Issue column", check(plan)[0])

    def test_link_to_another_repository(self):
        plan = "1. **Task.** [Issue](https://github.com/another/caliper/issues/1)"
        self.assertTrue(check(plan))

    def test_numbered_item_needs_its_own_link(self):
        plan = """\
- **Pull Requests.**
    1. **First.** [Issue](https://github.com/sternbild-org/caliper/issues/1)
    2. **Second.** `[Example](https://github.com/sternbild-org/caliper/issues/2)`
"""
        self.assertIn("plan.md:3:", check(plan)[0])

    def test_status_column_beside_issue(self):
        plan = """\
| Component | Issue | Status | Status |
|---|---|---|---|
| Transfer | [Issue](https://github.com/sternbild-org/caliper/issues/1) | Done | Done |
"""
        self.assertIn("Status", check(plan)[0])

    def test_repeated_status_cell(self):
        plan = """\
| Entry | Issue |
|---|---|
| Watch | [Issue](https://github.com/sternbild-org/caliper/issues/1) | Done |
"""
        self.assertIn("plan.md:3:", check(plan)[0])

    def test_closed_issue_keeps_its_link(self):
        # Closure changes the board field only. The URL stays the same.
        plan = """\
Entry | Issue
--- | ---
Watch | [Closed issue](https://github.com/sternbild-org/caliper/issues/1)
"""
        self.assertEqual(check(plan), [])

    def test_two_issues_do_not_identify_one_item(self):
        plan = ("1. **Task.** [First](https://github.com/sternbild-org/caliper/issues/1) "
                "[Second](https://github.com/sternbild-org/caliper/issues/2)")
        self.assertTrue(check(plan))

    def test_examples_and_untracked_tables(self):
        plan = """\
---
1. Title
---
~~~
| Entry | Status |
|---|---|
1. Example
~~~
| Component | Step |
|---|---|
| Demo Status | Move |
"""
        self.assertEqual(check(plan), [])

    def test_mixed_table_borders_and_pipes_in_code(self):
        plan = r"""| Entry | Issue |
|---|---|
| `A|B` | [Issue](https://github.com/sternbild-org/caliper/issues/1) |

Component | Issue
:--- | ---:
A \| B | [Issue](https://github.com/sternbild-org/caliper/issues/2)
"""
        self.assertEqual(check(plan), [])

    def test_duplicate_issue_column(self):
        plan = "Entry | Issue | Issue\n--- | --- | ---"
        self.assertIn("one Issue column", check(plan)[0])

"""The queue can reuse the views check independently of the optional wheel."""
import unittest
from unittest.mock import patch

from tests.commands.tools.test_queue_run import group
from tools.ci import queue_run


class QueueViewsTest(unittest.TestCase):
    @patch("tools.ci.queue_run.records")
    def test_views_and_scope_must_pass_in_the_selected_group(self, records):
        runs = group()
        web = next(run for run in runs if run["path"] == ".github/workflows/web.yml")
        # The wheel can fail after views passes. A skipped job can also mean a failed scope.
        web["conclusion"] = "failure"
        for scope, views, passed in (
            ("success", "success", True),
            ("success", "skipped", True),
            ("success", "failure", False),
            ("success", "cancelled", False),
            ("success", None, False),
            ("failure", "skipped", False),
            (None, "success", False),
        ):
            with self.subTest(scope=scope, views=views):
                jobs = [{"name": name, "conclusion": result}
                        for name, result in (("web-scope / scope", scope), ("views", views)) if result]
                records.side_effect = [runs, jobs]
                self.assertEqual(queue_run.lookup("landed"), runs if passed else [])
                records.assert_called_with(f'runs/{web["id"]}/jobs', "jobs")

        records.side_effect = [[run for run in runs if run != web] + [dict(web, head_branch="other")]]
        self.assertFalse(queue_run.lookup("landed"))

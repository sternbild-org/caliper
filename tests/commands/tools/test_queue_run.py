"""Only the required results of one merge group can replace a push run."""
import subprocess
import tempfile
import unittest
from io import StringIO
from pathlib import Path
from unittest.mock import patch

from tools.ci import queue_run


def group():
    return [
        dict(event="merge_group", head_sha="landed", head_branch="queue", path=f".github/workflows/{name}.yml",
             id=run_id, status="completed", conclusion="success")
        for run_id, name in enumerate(("build", "sanitizers", "identity", "boundaries", "layout", "web", "unused"))
    ]


class QueueRunTest(unittest.TestCase):
    def test_passed_group_returns_its_runs(self):
        runs = group()
        self.assertEqual(queue_run.passed_group(runs, "landed"), runs)

    def test_no_group_needs_the_full_run(self):
        self.assertFalse(queue_run.passed_group([], "landed"))

    def test_required_failure_needs_the_full_run(self):
        for run in group():
            if run["path"] in (".github/workflows/web.yml", ".github/workflows/unused.yml"):
                continue
            with self.subTest(workflow=run["path"]):
                runs = group()
                runs[run["id"]]["conclusion"] = "failure"
                self.assertFalse(queue_run.passed_group(runs, "landed"))

    def test_incomplete_group_needs_the_full_run(self):
        runs = group()
        runs[1].update(status="in_progress", conclusion=None)
        self.assertFalse(queue_run.passed_group(runs, "landed"))

    def test_only_one_group_on_the_landed_commit_counts(self):
        for other in (dict(head_sha="parent"), dict(head_branch="other"), dict(event="pull_request"),
                      dict(event="push"), dict(event="workflow_dispatch")):
            with self.subTest(other=other):
                runs = group()
                runs[0].update(other)
                self.assertFalse(queue_run.passed_group(runs, "landed"))

    def test_optional_failure_does_not_repeat_required_checks(self):
        for workflow in ("web", "unused"):
            with self.subTest(workflow=workflow):
                runs = group()
                failed = next(run for run in runs if run["path"].endswith(f"/{workflow}.yml"))
                failed.update(conclusion="failure")
                self.assertEqual(queue_run.passed_group(runs, "landed"), runs)

    def test_pull_request_artifacts_cannot_enter_the_group(self):
        runs = group()
        other = [dict(run, event="pull_request") for run in runs]
        self.assertEqual(queue_run.passed_group(other + runs, "landed"), runs)

    @patch("tools.ci.queue_run.subprocess.check_output", return_value='[{"workflow_runs":[1]},{"workflow_runs":[2]}]')
    def test_lookup_reads_every_page_for_the_hash(self, api):
        self.assertEqual(queue_run.records("runs?event=merge_group&head_sha=landed", "workflow_runs"), [1, 2])
        self.assertIn("--paginate", api.call_args.args[0])

    @patch("tools.ci.queue_run.records", side_effect=OSError)
    def test_unavailable_run_history_needs_the_full_run(self, _records):
        self.assertFalse(queue_run.lookup("landed"))

    @patch("tools.ci.queue_run.records")
    def test_latest_artifact_per_key_uses_the_producer_platform(self, records):
        # GitHub retains artifacts of previous attempts and other steps of the same run.
        records.return_value = [
            dict(name="queue-cache-Linux-ARM64_2_linux-_linux-build", id=12),
            dict(name="queue-cache-Linux-ARM64_1_linux-_linux-build", id=11),
            dict(name="queue-cache-macOS-ARM64_1_macos-release-_macos-build", id=13),
            dict(name="inventory-macos-release", id=14),
        ]
        selected = queue_run.archives([group()[0]])
        self.assertEqual([(row["runner"], row["artifact"]) for row in selected],
                         [("ubuntu-24.04-arm", 12), ("macos-15", 13)])

    @patch("tools.ci.queue_run.records")
    @patch("tools.ci.queue_run.subprocess.run")
    def test_failed_cache_watch_keeps_the_passed_group(self, watch, records):
        runs = group()
        web = next(run for run in runs if run["path"] == ".github/workflows/web.yml")
        web.update(status="in_progress", conclusion=None)
        jobs = [dict(name=name, conclusion="success") for name in ("web-scope / scope", "views")]
        responses = {"workflow_runs": runs, "jobs": jobs, "artifacts": []}
        records.side_effect = lambda endpoint, field: responses[field]
        command = ["gh", "run", "watch", str(web["id"])]
        watch.side_effect = subprocess.CalledProcessError(1, command)

        with tempfile.TemporaryDirectory() as temp, patch("sys.stdout", new_callable=StringIO) as log:
            output = Path(temp) / "output"
            with patch.dict("os.environ", GITHUB_SHA="landed", GITHUB_OUTPUT=str(output), PUBLISH_CACHES="true"):
                self.assertIsNone(queue_run.main())
            watch.assert_called_once_with(command, check=True, stdout=subprocess.DEVNULL)
            self.assertIn("::warning::", log.getvalue())
            self.assertEqual(output.read_text().splitlines(), ["passed=true", "archives=[]"])

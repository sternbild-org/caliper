"""Only the ten required checks of one merge group can replace a push run."""
import re
import subprocess
import tempfile
import unittest
from io import StringIO
from pathlib import Path
from unittest.mock import patch

import yaml

from tools.ci import queue_run

ROOT = Path(__file__).resolve().parents[3]
BUILD, WEB, UNUSED = (f".github/workflows/{name}.yml" for name in ("build", "web", "unused"))


class QueueRunTest(unittest.TestCase):
    def setUp(self):
        """A merge group of a native change whose jobs all passed."""
        self.runs = [dict(event="merge_group", head_sha="landed", head_branch="queue", path=path, id=path,
                          status="completed", conclusion="success") for path in (*queue_run.REQUIRED, UNUSED)]
        self.jobs = {path: dict.fromkeys(names, "success") for path, names in queue_run.REQUIRED.items()}
        self.jobs[BUILD].update({"macos-release": "success", "reach": "success"})
        self.jobs[WEB]["wheel"] = "success"
        self.artifacts = []
        api = patch("tools.ci.queue_run.records", side_effect=self.records)
        self.api = api.start()
        self.addCleanup(api.stop)
        output = patch("sys.stdout", new_callable=StringIO)
        self.log = output.start()
        self.addCleanup(output.stop)

    def records(self, endpoint, field):
        if field == "jobs":
            path = endpoint.removeprefix("runs/").removesuffix("/jobs")
            return [dict(name=name, conclusion=result) for name, result in self.jobs[path].items()]
        return {"workflow_runs": self.runs, "artifacts": self.artifacts}[field]

    def passed(self):
        return bool(queue_run.lookup("landed"))

    def main(self):
        with tempfile.TemporaryDirectory() as temp:
            output = Path(temp) / "output"
            with patch.dict("os.environ", GITHUB_SHA="landed", GITHUB_OUTPUT=str(output), PUBLISH_CACHES="true"):
                queue_run.main()
            return output.read_text().splitlines()

    def test_passed_group_returns_all_its_runs(self):
        self.assertEqual(queue_run.lookup("landed"), self.runs)

    def test_each_required_check_must_pass(self):
        for path, names in queue_run.REQUIRED.items():
            for name in names:
                # None is the conclusion of a job that waits or runs. A native change cannot skip a check.
                for result in ("failure", "cancelled", "timed_out", "skipped", None):
                    with self.subTest(check=name, result=result), patch.dict(self.jobs[path], {name: result}):
                        self.assertFalse(self.passed())
                with self.subTest(check=name, result="absent"), patch.dict(self.jobs[path]):
                    del self.jobs[path][name]
                    self.assertFalse(self.passed())

    def test_each_required_workflow_must_run(self):
        for path in queue_run.REQUIRED:
            with self.subTest(workflow=path):
                runs = [run for run in self.runs if run["path"] != path]
                with patch.object(self, "runs", runs):
                    self.assertFalse(self.passed())

    def test_docs_change_skips_the_native_checks(self):
        self.jobs[BUILD].update(dict.fromkeys(("macos-release", "windows", "linux", "reach"), "skipped"))
        self.jobs[WEB].update(views="skipped", wheel="skipped")
        self.assertTrue(self.passed())

    def test_optional_job_does_not_repeat_the_required_checks(self):
        for path, name in ((BUILD, "reach"), (WEB, "wheel")):
            run = next(run for run in self.runs if run["path"] == path)
            for status, result in (("completed", "failure"), ("in_progress", None)):
                with self.subTest(job=name, result=result), patch.dict(self.jobs[path], {name: result}), \
                        patch.dict(run, status=status, conclusion=result):
                    self.assertTrue(self.passed())

    def test_only_one_group_on_the_landed_commit_counts(self):
        for other in (dict(head_sha="parent"), dict(head_branch="other"), dict(event="pull_request"),
                      dict(event="push"), dict(event="workflow_dispatch")):
            with self.subTest(other=other), patch.dict(self.runs[0], other):
                self.assertFalse(self.passed())

    def test_second_run_cannot_hide_a_failure(self):
        self.jobs["second"] = dict(self.jobs[BUILD], windows="failure")
        self.runs.append(dict(self.runs[0], id="second"))
        self.assertFalse(self.passed())

    def test_pull_request_runs_cannot_enter_the_group(self):
        queue = list(self.runs)
        self.runs[:0] = [dict(run, event="pull_request") for run in queue]
        self.assertEqual(queue_run.lookup("landed"), queue)

    def test_failed_request_selects_the_original_jobs(self):
        failure = subprocess.CalledProcessError(1, ["gh", "api"])
        for unavailable in ("workflow_runs", "jobs"):
            def records(endpoint, field, unavailable=unavailable):
                if field == unavailable:
                    raise failure
                return self.records(endpoint, field)

            with self.subTest(unavailable=unavailable):
                self.api.side_effect = records
                self.assertEqual(self.main(), ["passed=false"])
                self.assertIn("::warning::", self.log.getvalue())

    def test_required_checks_exist_in_their_workflows(self):
        for path, names in queue_run.REQUIRED.items():
            jobs = (ROOT / path).read_text(encoding="utf-8").partition("\njobs:\n")[2].splitlines()
            for name in (*names, "macos-release") if path == BUILD else names:
                with self.subTest(workflow=path, job=name):
                    self.assertIn(f"  {name}:", jobs)

    def test_latest_artifact_per_key_uses_the_producer_platform(self):
        source = ".github/actions/save-cache/action.yml"
        steps = yaml.load((ROOT / source).read_text(encoding="utf-8"), Loader=yaml.BaseLoader)["runs"]["steps"]
        template = next(step["with"]["name"] for step in steps if step.get("id") == "upload")

        def artifact(platform, attempt, job, key):
            system, arch = platform.split("-")
            values = {"runner.os": system, "runner.arch": arch, "github.run_attempt": str(attempt),
                      "github.job": job, "env.SHARD": "", "inputs.key": key}
            return re.sub(r"\$\{\{\s*([\w.]+)\s*\}\}", lambda m: values[m[1]], template)

        # GitHub retains artifacts of previous attempts and other steps of the same run.
        self.artifacts = [
            dict(name=artifact("Linux-ARM64", 2, "linux", "linux_build"), id=12),
            dict(name=artifact("Linux-ARM64", 1, "linux", "linux_build"), id=11),
            dict(name=artifact("macOS-ARM64", 1, "macos-release", "macos-build"), id=13),
            dict(name="inventory-macos-release", id=14),
        ]
        selected = queue_run.archives(self.runs[:1])
        self.assertEqual([(row["runner"], row["artifact"], row["key"], row["owner"]) for row in selected],
                         [(queue_run.RUNNERS["Linux-ARM64"], 12, "linux_build", "linux-"),
                          (queue_run.RUNNERS["macOS-ARM64"], 13, "macos-build", "macos-release-")], source)

    @patch("tools.ci.queue_run.subprocess.run")
    def test_failed_cache_watch_keeps_the_passed_group(self, watch):
        web = next(run for run in self.runs if run["path"] == WEB)
        web.update(status="in_progress", conclusion=None)
        command = ["gh", "run", "watch", WEB]
        watch.side_effect = subprocess.CalledProcessError(1, command)
        self.assertEqual(self.main(), ["passed=true", "archives=[]"])
        watch.assert_called_once_with(command, check=True, stdout=subprocess.DEVNULL)
        self.assertIn("::warning::", self.log.getvalue())


class RecordsTest(unittest.TestCase):
    @patch("tools.ci.queue_run.subprocess.check_output", return_value='[{"workflow_runs":[1]},{"workflow_runs":[2]}]')
    def test_lookup_reads_every_page(self, api):
        self.assertEqual(queue_run.records("runs?event=merge_group&head_sha=landed", "workflow_runs"), [1, 2])
        self.assertIn("--paginate", api.call_args.args[0])

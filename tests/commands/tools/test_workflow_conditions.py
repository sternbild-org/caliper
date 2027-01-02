"""GitHub applies the skip of a job to its whole chain of dependents, unless a condition has a status function.

A direct dependent can answer the skip with such a condition and run. The jobs behind it skip all the same,
and the run reports no failure. Thus each job behind a job that can skip needs its own status function.
"""
import re
import subprocess
import sys
import unittest
from itertools import product
from pathlib import Path

import yaml

ROOT = Path(__file__).resolve().parents[3]
WORKFLOWS = ROOT / ".github/workflows"
sys.path.insert(0, str(ROOT / "tools/ci"))

from queue_run import REQUIRED  # noqa: E402

# GitHub Actions, Evaluate expressions, Status check functions.
STATUS = re.compile(r"\b(always|cancelled|failure|success)\s*\(")


def silent_skips(jobs):
    """Name each job without a status function that a skipped job farther up its chain would skip."""
    def needs(name):
        value = jobs[name].get("needs", [])
        return [value] if isinstance(value, str) else value

    def chain(name):
        return {job for direct in needs(name) for job in (direct, *chain(direct))}

    return [name for name, job in jobs.items() if not STATUS.search(job.get("if", ""))
            and any("if" in jobs[other] for other in chain(name) - set(needs(name)))]


class WorkflowConditionsTest(unittest.TestCase):
    def test_no_skipped_job_skips_a_later_job_silently(self):
        for path in sorted(WORKFLOWS.glob("*.yml")):
            with self.subTest(workflow=path.name):
                # BaseLoader keeps each condition as text, as in check_reach.py.
                jobs = yaml.load(path.read_text(encoding="utf-8"), Loader=yaml.BaseLoader)["jobs"]
                self.assertEqual(silent_skips(jobs), [])

    def test_skip_reaches_a_job_behind_a_job_that_runs(self):
        jobs = {"queue": {"if": "github.event_name == 'push'"},
                "scope": {"needs": "queue", "if": "!cancelled()"},
                "sources": {"needs": ["scope"], "if": "needs.scope.outputs.native == 'true'"}}
        self.assertEqual(silent_skips(jobs), ["sources"])
        jobs["sources"]["if"] = "!cancelled() && needs.scope.outputs.native == 'true'"
        self.assertEqual(silent_skips(jobs), [])


class CompilerArchiveJobTest(unittest.TestCase):
    job = "replaced-compiler-archives"

    def test_only_the_cleanup_job_can_delete_archives(self):
        writers = []
        for path in sorted(WORKFLOWS.glob("*.y*ml")):
            workflow = yaml.load(path.read_text(encoding="utf-8"), Loader=yaml.BaseLoader)
            for name, scope in [("", workflow), *workflow["jobs"].items()]:
                permissions = scope.get("permissions", {})
                if permissions == "write-all" or (isinstance(permissions, dict) and permissions.get("actions") == "write"):
                    writers.append((path.name, name, permissions))
        self.assertEqual(writers, [("build.yml", self.job, {"contents": "read", "actions": "write"})])

    def test_cleanup_requires_an_uncancelled_default_branch_push_to_this_repository(self):
        build = yaml.load((WORKFLOWS / "build.yml").read_text(encoding="utf-8"), Loader=yaml.BaseLoader)
        self.assertEqual(build["permissions"], {"contents": "read"})
        job = build["jobs"][self.job]
        self.assertEqual(job["if"], "${{ !cancelled() && github.event_name == 'push' && "
                                    "github.repository == 'sternbild-org/caliper' && "
                                    "github.ref == format('refs/heads/{0}', github.event.repository.default_branch) }}")
        checkout, cleanup = job["steps"]
        self.assertTrue(checkout["uses"].startswith("actions/checkout@"))
        self.assertEqual(checkout["with"], {"ref": "${{ github.sha }}", "persist-credentials": "false"})
        self.assertNotIn("env", job)
        self.assertNotIn("env", checkout)
        self.assertEqual(cleanup["env"], {"GH_TOKEN": "${{ github.token }}"})
        self.assertEqual(cleanup["run"], "python3 tools/ci/replaced_compiler_archives.py")

    def test_cleanup_follows_the_build_writers_and_decides_no_check(self):
        jobs = yaml.load((WORKFLOWS / "build.yml").read_text(encoding="utf-8"), Loader=yaml.BaseLoader)["jobs"]
        # The package action saves only for the archive build. The disk image job reads the same archive.
        writers = {name for name, job in jobs.items() for step in job.get("steps", [])
                   if step.get("uses") == "./.github/actions/save-compiler-cache"
                   or (step.get("uses") == "./.github/actions/package-macos"
                       and step.get("with", {}).get("disk-image") == "false")}
        self.assertEqual(set(jobs[self.job]["needs"]), writers)
        self.assertNotIn(self.job, REQUIRED[".github/workflows/build.yml"])
        for job in jobs.values():
            self.assertNotIn(self.job, job.get("needs", []))


class ReportUploadTest(unittest.TestCase):
    """Only uploads that supply a required check, a package or the site can fail a check."""

    def test_only_views_and_source_lists_can_fail_a_check_at_upload(self):
        def uploads(steps):
            """Count the uploads that can fail a job."""
            count = 0
            for step in steps:
                uses = step.get("uses", "")
                if uses.startswith("./.github/actions/"):
                    action = yaml.load((ROOT / uses / "action.yml").read_text(encoding="utf-8"), Loader=yaml.BaseLoader)
                    count += uploads(action["runs"]["steps"])
                else:
                    count += uses.startswith("actions/upload-artifact@") and step.get("continue-on-error") != "true"
            return count

        found = {}
        for path, checks in REQUIRED.items():
            jobs = yaml.load((ROOT / path).read_text(encoding="utf-8"), Loader=yaml.BaseLoader)["jobs"]
            behind = list(checks)
            for name in behind:
                needs = jobs[name].get("needs", [])
                behind += {needs} if isinstance(needs, str) else needs
            found.update((name, count) for name in behind if (count := uploads(jobs[name].get("steps", []))))
        # The wheel and site need the views. Boundaries needs the source list of each platform.
        self.assertEqual(found, {"views": 1, "sources": 1})


class DocsCheckTest(unittest.TestCase):
    """A required check without a result blocks the pull request or the merge group."""

    def setUp(self):
        self.workflow = yaml.load((WORKFLOWS / "docs.yml").read_text(encoding="utf-8"), Loader=yaml.BaseLoader)

    def test_each_pull_request_and_merge_group_starts_the_docs_workflow(self):
        for event in ("pull_request", "merge_group"):
            with self.subTest(event=event):
                self.assertIn(event, self.workflow["on"])
                filters = {"paths", "paths-ignore", "branches", "branches-ignore"}
                self.assertEqual(filters & set(self.workflow["on"][event]), set())

    def test_docs_joins_each_other_job_under_a_fixed_name(self):
        jobs = self.workflow["jobs"]
        self.assertEqual(jobs["docs"].get("name", "docs"), "docs")
        self.assertEqual(set(jobs["docs"]["needs"]), set(jobs) - {"docs"})

    def test_docs_passes_only_after_the_check_or_an_explicit_skip(self):
        step, = self.workflow["jobs"]["docs"]["steps"]
        self.assertEqual(step["env"], {"SCOPE": "${{ needs.scope.result }}",
                                       "SELECTED": "${{ needs.scope.outputs.selected }}",
                                       "CHECK": "${{ needs.check.result }}"})
        # GitHub Actions, needs context. A failed scope job gives an empty output.
        results = ("success", "failure", "cancelled", "skipped")
        passed = [case for case in product(results, ("true", "false", ""), results)
                  if subprocess.run(["bash", "-e", "-c", step["run"]],
                                    env=dict(zip(("SCOPE", "SELECTED", "CHECK"), case, strict=True))).returncode == 0]
        self.assertEqual(passed, [("success", "true", "success"), ("success", "false", "skipped")])


if __name__ == "__main__":
    unittest.main()

"""GitHub applies the skip of a job to its whole chain of dependents, unless a condition has a status function.

A direct dependent can answer the skip with such a condition and run. The jobs behind it skip all the same,
and the run reports no failure. Thus each job behind a job that can skip needs its own status function.
"""
import re
import subprocess
import unittest
from itertools import product
from pathlib import Path

import yaml

WORKFLOWS = Path(__file__).resolve().parents[3] / ".github/workflows"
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
        step = self.workflow["jobs"]["docs"]["steps"][0]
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

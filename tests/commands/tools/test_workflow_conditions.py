"""GitHub applies the skip of a job to its whole chain of dependents, unless a condition has a status function.

A direct dependent can answer the skip with such a condition and run. The jobs behind it skip all the same,
and the run reports no failure. Thus each job behind a job that can skip needs its own status function.
"""
import re
import unittest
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


if __name__ == "__main__":
    unittest.main()

"""Check the columns of the reach report against small workflow declarations and inventories."""

import unittest
from pathlib import Path

from tools.ci import workflow_jobs


class StagesTests(unittest.TestCase):
    def test_reusable_job_receives_only_its_callers_events(self):
        jobs = [
            (Path("build.yml"), {"push": {"branches": ["main"]}, "pull_request": "",
                                 "merge_group": "", "workflow_dispatch": ""}, "Build / native",
             {"uses": "./queue.yml", "if": "github.event_name != 'pull_request'"}, []),
            (Path("queue.yml"), "workflow_call", "Queue / check", {}, []),
            (Path("release.yml"), {"push": {"tags": ["v*"]}, "workflow_dispatch": ""}, "Release / package", {}, []),
        ]
        _, native, check, package = workflow_jobs.stages(jobs)
        self.assertEqual(native[2:6], ("", "yes", "yes", "yes"))
        self.assertEqual(check[2:7], (*native[2:6], "workflow_call"))
        self.assertEqual(package[2:7], ("", "", "", "yes", "tags v*"))

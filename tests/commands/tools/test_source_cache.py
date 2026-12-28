"""Source cache readers share prefixes, but each job and shard needs its own immutable key."""
import os
import subprocess
import tempfile
import unittest
from pathlib import Path

import yaml

ACTION = Path(__file__).resolve().parents[3] / ".github/actions/source-cache/action.yml"


def keys(workflow, job, shard=""):
    steps = yaml.safe_load(ACTION.read_text())["runs"]["steps"]
    scope = next(step for step in steps if step.get("id") == "scope")
    restore = next(step["with"] for step in steps if "restore-keys" in step.get("with", {}))
    with tempfile.TemporaryDirectory() as folder:
        output, env = Path(folder) / "output", Path(folder) / "env"
        subprocess.run(["bash", "-e", "-c", scope["run"]], check=True, env={
            **os.environ, "GITHUB_OUTPUT": str(output), "GITHUB_ENV": str(env), "RUNNER_TEMP": folder,
            "RUNNER_OS": "macOS", "RUNNER_ARCH": "ARM64", "PINS": "pins", "GITHUB_RUN_ID": "1",
            "GITHUB_RUN_ATTEMPT": "1", "GITHUB_WORKFLOW": workflow, "GITHUB_JOB": job, "SHARD": shard,
        })
        key = dict(line.split("=", 1) for line in env.read_text().splitlines())["CALIPER_SOURCE_CACHE_KEY"]
        prefixes = restore["restore-keys"]
        for line in output.read_text().splitlines():
            name, value = line.split("=", 1)
            prefixes = prefixes.replace("${{ steps.scope.outputs." + name + " }}", value)
        return key, prefixes.splitlines()


class SourceCacheTest(unittest.TestCase):
    def test_other_workflows_can_restore_the_same_archives_before_the_job_fallback(self):
        key, _ = keys("Build", "macos-release")
        _, prefixes = keys("Unused Code", "sources")
        self.assertEqual(prefixes, ["sources-macOS-ARM64-pins-", "sources-macOS-ARM64-",
                                    "sources-Unused-Code-sources-macOS-ARM64-"])
        self.assertTrue(key.startswith(prefixes[0]))

    def test_parallel_jobs_and_shards_save_under_distinct_keys(self):
        producers = [("asan-all", "main"), ("tsan-all", "main"), ("tsan-all", "stress")]
        self.assertEqual(len({keys("Sanitizers", job, shard)[0] for job, shard in producers}), len(producers))

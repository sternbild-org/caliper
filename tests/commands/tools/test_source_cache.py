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


def saves(matched, restored, added=()):
    """Whether the save step supplies the folder after a restore of the key ``matched`` with these archives."""
    steps = {step["id"]: step for step in yaml.safe_load(ACTION.read_text())["runs"]["steps"] if "id" in step}
    with tempfile.TemporaryDirectory() as folder:
        sources, output = Path(folder) / "caliper-sources", Path(folder) / "output"
        sources.mkdir()
        env = {**os.environ, "GITHUB_OUTPUT": str(output), "RUNNER_TEMP": folder,
               "CALIPER_SOURCE_CACHE_DIR": str(sources), "MATCHED": matched, "PREFIX": "sources-Linux-ARM64-"}
        for step, archives in (("before", restored), ("check", added)):
            for name in archives:
                (sources / name).touch()
            subprocess.run(["bash", "-e", "-o", "pipefail", "-c", steps[step]["run"]], check=True, env=env)
        return output.read_text() == "changed=true\n"


class SourceCacheTest(unittest.TestCase):
    def test_a_copy_from_the_old_job_cache_supplies_the_first_shared_save(self):
        self.assertTrue(saves("sources-Build-linux-Linux-ARM64-pins-1-1", ["arrow", "volk"]))

    def test_a_shared_copy_with_no_addition_is_not_saved_again(self):
        for pins in ("pins", "other"):
            self.assertFalse(saves(f"sources-Linux-ARM64-{pins}-1-1-linux", ["arrow", "volk"]))

    def test_an_added_archive_supplies_a_save(self):
        for matched, restored in (("sources-Linux-ARM64-pins-1-1-linux", ["arrow"]), ("", [])):
            self.assertTrue(saves(matched, restored, ["volk"]))

    def test_other_workflows_can_restore_the_same_archives_before_the_job_fallback(self):
        key, _ = keys("Build", "macos-release")
        _, prefixes = keys("Unused Code", "sources")
        self.assertEqual(prefixes, ["sources-macOS-ARM64-pins-", "sources-macOS-ARM64-",
                                    "sources-Unused-Code-sources-macOS-ARM64-"])
        self.assertTrue(key.startswith(prefixes[0]))

    def test_parallel_jobs_and_shards_save_under_distinct_keys(self):
        producers = [("asan-all", "main"), ("tsan-all", "main"), ("tsan-all", "stress")]
        self.assertEqual(len({keys("Sanitizers", job, shard)[0] for job, shard in producers}), len(producers))

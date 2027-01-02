"""Check the inputs that GitHub Actions must resolve before a step can read another file."""

import tomllib
import unittest
from pathlib import Path

import yaml

from tools.ci.queue_run import RUNNERS

ROOT = Path(__file__).resolve().parents[3]


def documents(folder, pattern):
    # BaseLoader preserves the event key "on" and the spelling of versions.
    return {path.relative_to(ROOT).as_posix(): yaml.load(path.read_text(encoding="utf-8"), Loader=yaml.BaseLoader)
            for path in sorted((ROOT / ".github" / folder).glob(pattern))}


def steps(document):
    for job in [document.get("runs", {}), *document.get("jobs", {}).values()]:
        yield from job.get("steps", [])


def action(document, name):
    # The declaration is the direct call, distinct from subcommands such as cache/restore.
    return next(step for step in steps(document) if step.get("uses", "").partition("@")[0] == name)


class WorkflowInputsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.workflows = documents("workflows", "*.y*ml")
        cls.documents = cls.workflows | documents("actions", "**/action.y*ml")
        cls.build = cls.workflows[".github/workflows/build.yml"]

    def test_action_references_match_the_owner_of_each_action(self):
        # GitHub requires a literal action reference. All subcommands use the same repository revision.
        owners = {
            "actions/cache": ".github/actions/main-cache/action.yml",
            "actions/upload-artifact": ".github/actions/upload-report/action.yml",
            **{f"actions/{name}": ".github/workflows/build.yml"
               for name in ("checkout", "download-artifact", "setup-node", "setup-python")},
        }
        for name, owner in owners.items():
            revision = action(self.documents[owner], name)["uses"].partition("@")[2]
            self.assertTrue(revision, f"{owner} must declare the revision of {name}")
            for path, document in self.documents.items():
                for step in steps(document):
                    target, _, ref = step.get("uses", "").partition("@")
                    if target == name or target.startswith(name + "/"):
                        with self.subTest(path=path, action=target):
                            self.assertEqual(ref, revision, f"{owner} declares the revision of {name}")

    def test_setup_actions_use_the_package_minimum_and_browser_build_version(self):
        with (ROOT / "pyproject.toml").open("rb") as source:
            minimum = tomllib.load(source)["project"]["requires-python"].removeprefix(">=")
        node = action(self.build, "actions/setup-node")["with"]["node-version"]
        for path, document in self.documents.items():
            for step in steps(document):
                name = step.get("uses", "").partition("@")[0]
                inputs = step.get("with", {})
                with self.subTest(path=path, action=name):
                    if name == "actions/setup-python":
                        self.assertEqual(inputs.get("python-version"), minimum, "pyproject.toml project.requires-python")
                    if name == "actions/setup-node":
                        self.assertEqual(inputs.get("node-version"), node, ".github/workflows/build.yml setup-node")

    def test_sanitizers_use_the_acceptance_torch_of_the_native_build(self):
        key = "ACCEPTANCE_TORCH_VERSION"
        self.assertEqual(self.workflows[".github/workflows/sanitizers.yml"]["env"][key], self.build["env"][key],
                         f".github/workflows/build.yml env.{key}")

    def test_native_push_filters_match(self):
        filters = self.workflows[".github/workflows/sanitizers.yml"]["on"]["push"]
        self.assertEqual(filters["paths-ignore"], self.build["on"]["push"]["paths-ignore"],
                         ".github/workflows/build.yml on.push.paths-ignore")

    def test_draft_aware_jobs_receive_the_same_review_events(self):
        for name in ("interp", "sanitizers", "web", "wgsl"):
            with self.subTest(workflow=name):
                review = self.workflows[f".github/workflows/{name}.yml"]["on"]["pull_request"]
                self.assertEqual(review["types"], self.build["on"]["pull_request"]["types"],
                                 ".github/workflows/build.yml on.pull_request.types")

    def test_jobs_use_the_queue_image_for_their_platform(self):
        # Cache archives depend on the platform and the compression tools of its runner image.
        # The status and tool jobs use the Linux x64 image even when they report another platform.
        platforms = {
            "macOS-ARM64": {"macos-release", "macos-long", "macos-debug", "macos-package", "macos-image",
                            "macos-arm64", "asan-all", "tsan-all", "views", "wheel"},
            "Linux-ARM64": {"linux", "sender", "linux-asan", "linux-tsan", "linux-wheel"},
            "Windows-X64": {"windows"},
        }
        source = "tools/ci/queue_run.py RUNNERS"
        for path, workflow in self.workflows.items():
            for name, job in workflow["jobs"].items():
                if "runs-on" not in job:
                    continue  # A reusable workflow selects its own runner.
                with self.subTest(workflow=path, job=name):
                    runner = job["runs-on"]
                    if runner == "${{ matrix.runner }}":
                        # The queue receives each image directly from RUNNERS.
                        self.assertEqual(path, ".github/workflows/queue.yml")
                    elif runner == "${{ matrix.os }}":
                        matrix = job["strategy"]["matrix"]
                        images = matrix.get("os") or [entry["os"] for entry in matrix["include"]]
                        targets = ["macOS-ARM64", "Windows-X64"]
                        if name == "sources":
                            targets.append("Linux-ARM64")
                        self.assertCountEqual(images, [RUNNERS[key] for key in targets], source)
                    else:
                        key = next((key for key, jobs in platforms.items() if name in jobs), "Linux-X64")
                        self.assertEqual(runner, RUNNERS[key], f"{source}[{key}]")

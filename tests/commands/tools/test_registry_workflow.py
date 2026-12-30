"""Docs workflow coverage of registry outputs."""

import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parents[3] / "tools"
if str(HERE / "registry") not in sys.path:
    sys.path.insert(0, str(HERE / "registry"))

import registry  # noqa: E402


class DocsWorkflowTest(unittest.TestCase):
    def test_a_change_of_each_registry_output_starts_the_drift_check(self):
        workflow = (HERE.parent / ".github/workflows/docs.yml").read_text(encoding="utf-8")
        self.assertIn("- run: python tools/registry/registry.py --check\n", workflow)
        paths = re.search(r"^      filter: >-\n((?: {8}\S.*\n)+)", workflow, re.MULTILINE)[1].split()
        # In a path filter of GitHub Actions, * stops at a slash and ** does not.
        filters = [re.compile(re.escape(p).replace(r"\*\*", ".*").replace(r"\*", "[^/]*")) for p in paths]
        outputs = {target.rel for handler in registry.HANDLERS.values()
                   for target in (*handler.full_targets, *handler.block_targets)}
        generators = {f"tools/registry/{path.name}" for path in (HERE / "registry").glob("registry*.py")}
        self.assertEqual([p for p in sorted(outputs | generators) if not any(f.fullmatch(p) for f in filters)], [])


class RegistryWorkflowSelection(unittest.TestCase):
    @staticmethod
    def workflow(path):
        # Only the Docs suite needs YAML and the Ruby interpreter of the scope job.
        import yaml

        return yaml.load(path.read_text(encoding="utf-8"), Loader=yaml.BaseLoader)

    def test_registry_inputs_select_docs_for_both_review_events(self):
        workflows = HERE.parent / ".github/workflows"
        docs = self.workflow(workflows / "docs.yml")
        queue = self.workflow(workflows / "queue.yml")
        scope = docs["jobs"]["scope"]
        self.assertEqual(scope["uses"], "./.github/workflows/queue.yml")
        self.assertNotIn("if", scope)
        self.assertEqual(docs["jobs"]["check"]["needs"], "scope")
        self.assertEqual(docs["jobs"]["check"]["if"], "needs.scope.outputs.selected == 'true'")
        job = queue["jobs"]["scope"]
        self.assertEqual(queue["on"]["workflow_call"]["outputs"]["selected"]["value"],
                         "${{ jobs.scope.outputs.selected }}")
        self.assertEqual(job["outputs"]["selected"],
                         "${{ steps.group.outputs.passed != 'true' && steps.paths.outputs.match != 'false' }}")
        steps = {step["id"]: step for step in job["steps"] if "id" in step}
        self.assertEqual(steps["group"]["if"], "github.event_name == 'push' && github.ref == 'refs/heads/main'")
        paths = steps["paths"]
        self.assertEqual(paths["if"], "(inputs.paths != '' || inputs.filter != '') && "
                         "(github.event_name == 'pull_request' || github.event_name == 'merge_group')")
        self.assertEqual(paths["env"]["FILTER"], "${{ inputs.filter }}")
        self.assertEqual(paths["env"]["BASE"],
                         "${{ github.event.pull_request.base.sha || github.event.merge_group.base_sha }}")
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)

            def git(*args):
                return subprocess.check_output(["git", "-c", "user.name=Test", "-c", "user.email=test@agents.invalid",
                                                *args], cwd=root, text=True).strip()

            git("init", "-q")
            git("commit", "-qm", "Base", "--allow-empty")
            for name in ("registry/commands.toml", "tools/registry/registry_commands.py"):
                base = git("rev-parse", "HEAD")
                (root / name).parent.mkdir(parents=True)
                (root / name).touch()
                git("add", name)
                git("commit", "-qm", name)
                for event in ("pull_request", "merge_group"):
                    with self.subTest(event=event, path=name):
                        self.assertIn(event, docs["on"])
                        output = root / "output"
                        output.write_text("", encoding="utf-8")
                        env = dict(os.environ, BASE=base, FILTER=scope["with"]["filter"],
                                   GITHUB_EVENT_NAME=event, GITHUB_OUTPUT=str(output))
                        subprocess.run([paths["shell"], "-e", "-c", paths["run"]], check=True, cwd=root, env=env)
                        self.assertEqual(output.read_text(encoding="utf-8").strip(), "match=true")

    def test_only_the_registry_ctest_entry_omits_document_validation(self):
        option = "--without-json-schema-documents"
        root = HERE.parent
        files = subprocess.check_output(
            ["git", "ls-files", "CMakeLists.txt", "*/CMakeLists.txt", "*.cmake", "*.cmake.in"],
            cwd=root, text=True,
        ).splitlines()
        for name in files:
            count = (root / name).read_text(encoding="utf-8").count(option)
            self.assertEqual(count, 1 if name == "CMakeLists.txt" else 0, name)
        self.assertRegex((root / "CMakeLists.txt").read_text(encoding="utf-8"),
                         rf"add_test\(\s*NAME\s+caliper_registry\s+COMMAND\s+[^)]*{option}\b")
        for folder in ("workflows", "actions"):
            for path in (root / ".github" / folder).rglob("*.y*ml"):
                with self.subTest(path=path):
                    workflow = self.workflow(path)
                    jobs = workflow["jobs"].values() if folder == "workflows" else [workflow["runs"]]
                    for job in jobs:
                        for step in job.get("steps", []):
                            self.assertNotIn(option, step.get("run", ""))

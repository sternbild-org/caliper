"""Coverage must come from a selector or a recorded result."""
import contextlib
import importlib
import json
import shlex
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools" / "ci"))

import check_reach  # noqa: E402


class ReachTests(unittest.TestCase):
    def test_unit_selection_keeps_excluded_files_in_their_own_job(self):
        root = "tests/commands/tools"
        boundary = f"{root}/test_boundaries.py"
        selection = (f"git ls-files -z -- {root}/test_check_reach.py {boundary} ':!{boundary}' "
                     "| xargs -0 -r python -m unittest -v")
        cases = set(check_reach.unit_selection(selection))
        self.assertIn(f"{root}/test_check_reach.py::ReachTests.{self.id().split('.')[-1]}", cases)
        self.assertEqual({case.partition("::")[0] for case in cases}, {f"{root}/test_check_reach.py"})
        self.assertEqual(list(check_reach.unit_selection(f"python -m unittest {boundary}")), [boundary])

    def test_unit_selection_needs_no_package_of_the_selected_files(self):
        with tempfile.TemporaryDirectory() as temp, contextlib.chdir(temp):
            Path("test_tool.py").write_text(
                "import a_package_of_another_job, unittest\n"
                "class Shared:\n    def test_shared(self): pass\n"
                "class First(Shared, unittest.TestCase):\n    def test_first(self): pass\n    def helper(self): pass\n"
                "class Second(Shared, unittest.TestCase):\n    async def test_second(self): pass\n"
                "class Plain:\n    def test_plain(self): pass\n")
            with patch.object(check_reach, "tracked", return_value=["test_tool.py"]):
                cases = list(check_reach.unit_selection("git ls-files -z -- '*.py' | xargs -0 -r python -m unittest -v"))
        self.assertCountEqual(cases, [f"test_tool.py::{name}" for name in (
            "First.test_first", "First.test_shared", "Second.test_second", "Second.test_shared")])

    def test_unit_selection_gives_each_case_that_unittest_loads(self):
        line, = (line for *_, script in check_reach.workflows() for line in script.splitlines()
                 if line.startswith("git ls-files") and " -m unittest " in line)
        loaded = set()
        for path in check_reach.tracked(*shlex.split(line.partition("|")[0])[4:]):
            module = importlib.import_module(path.removesuffix(".py").replace("/", "."))
            # A file can import a suite of a sibling. The sibling gives the cases of that suite.
            loaded.update(f"{path}::{cls.__name__}.{name}" for cls in vars(module).values()
                          if isinstance(cls, type) and issubclass(cls, unittest.TestCase) and cls.__module__ == module.__name__
                          for name in unittest.defaultTestLoader.getTestCaseNames(cls))
        cases = list(check_reach.unit_selection(line))
        self.assertEqual(len(cases), len(set(cases)))
        self.assertEqual(set(cases), loaded)

    def test_the_gpu_mark_gives_a_case_its_local_gate(self):
        with tempfile.TemporaryDirectory() as temp, contextlib.chdir(temp):
            Path("test_device.py").write_text(
                "import pytest\n"
                "@pytest.mark.gpu(device='cuda')\ndef test_publisher(): pass\n"
                "@pytest.mark.gpu(device='cuda', devices=2)\ndef test_labels(): pass\n"
                "@pytest.mark.gpu\ndef test_metal_or_cuda(): pass\n"
                "def test_host(): pass\n")
            gates = dict(check_reach.local_python(["test_device.py"]))
        self.assertEqual(gates, {
            "test_device.py::test_publisher": "Local Python (DGX Spark)",
            "test_device.py::test_labels": "Local Python (two CUDA devices)",
            "test_device.py::test_metal_or_cuda": "Local Python (Mac)",
        })

    @patch.object(check_reach, "tracked", return_value=[])
    @patch.object(check_reach, "browser_cases", return_value=["view.spec.ts:1:1"])
    def test_browser_jobs_select_their_own_workspaces(self, cases, _tracked):
        rows = check_reach.browser_suites([
            ("views", "npm run test:browser --workspaces -- --grep-invert @long --project=canvas2d --reporter=list"),
            ("long", "npx playwright test --project=webgpu --grep @long --reporter=list test/view.spec.ts"),
        ])
        self.assertEqual(rows["web/test/view.spec.ts:1:1"], {"views", "long"})
        self.assertEqual(rows["sdk/js/tests/view.spec.ts:1:1"], {"views"})
        cases.assert_any_call("sdk/js", ["--grep-invert", "@long", "--project=canvas2d"])
        cases.assert_any_call("web", ["--project=webgpu", "--grep", "@long", "test/view.spec.ts"])

    @patch.object(check_reach, "tracked", return_value=[])
    @patch.object(check_reach, "browser_cases", return_value=[
        "[swiftshader] › js-scene.spec.ts:1:1 › draws", "[swiftshader] › js-scene.spec.ts:2:1 › reports",
    ])
    def test_only_the_browser_archive_check_reaches_the_installed_scene(self, cases, _tracked):
        command = "node tools/package/check-js.mjs"
        rows = check_reach.browser_suites([
            ("archive", command),
            ("views", command + " --browser"),
            ("other", "node other.mjs --browser"),
        ])
        for case in ("js-scene.spec.ts:1:1 › draws", "js-scene.spec.ts:2:1 › reports"):
            self.assertEqual(rows["tests/install/" + case], {"views"})
        cases.assert_any_call("tests/install", ["--project=swiftshader", "js-scene.spec.ts"])

    def test_only_the_selected_kind_and_its_parents_have_a_job(self):
        config = {
            "configurePresets": [{"name": "base", "hidden": True}, {"name": "app", "inherits": "base"}],
            "buildPresets": [{"name": "app"}],
            "testPresets": [{"name": "unused"}],
        }
        rows = dict(check_reach.presets(config, [("build", "cmake --preset app")]))
        self.assertEqual(rows["configure preset base"], ["build"])
        self.assertEqual(rows["configure preset app"], ["build"])
        self.assertFalse(rows["build preset app"])
        self.assertFalse(rows["test preset unused"])

    @patch.object(check_reach, "tracked", return_value=[])
    def test_an_unselected_registration_fails_even_when_another_suite_passes(self, _tracked):
        with tempfile.TemporaryDirectory() as temp:
            data = dict(tests={"runs": [], "lost": ["long"]}, results={"runs": "passed"}, scripts={}, native={})
            for job in check_reach.JOBS:
                (Path(temp) / f"{job}.json").write_text(json.dumps(data))
            with self.assertRaisesRegex(SystemExit, "lost"):
                check_reach.report(Path(temp))

    def test_an_absent_inventory_names_its_job(self):
        with tempfile.TemporaryDirectory() as temp:
            absent, *present = check_reach.JOBS
            for job in present:
                (Path(temp) / f"{job}.json").write_text("{}")
            with self.assertRaisesRegex(SystemExit, f"No inventory from {absent}[.]"):
                check_reach.report(Path(temp))

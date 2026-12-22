"""Coverage must come from a selector or a recorded result."""
import io
import json
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools"))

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

    @patch.object(check_reach, "tracked", return_value=[])
    @patch.object(check_reach, "browser_cases", return_value=["view.spec.ts:1:1"])
    def test_browser_lanes_select_their_own_workspaces(self, cases, _tracked):
        command = ("npm run test:browser ${{ inputs.nightly && '--workspace web' || '--workspaces' }} -- "
                   "${{ inputs.nightly && '--grep @nightly' || '--grep-invert @nightly' }} --project=canvas2d")
        rows = check_reach.browser_suites([("browser", command)])
        self.assertEqual(rows["web/test/view.spec.ts:1:1"], {"browser (merge)", "browser (nightly)"})
        self.assertEqual(rows["sdk/js/tests/view.spec.ts:1:1"], {"browser (merge)"})
        cases.assert_any_call("sdk/js", ["--grep-invert", "@nightly", "--project=canvas2d"])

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
            data = dict(tests={"runs": [], "lost": ["nightly"]}, results={"runs": "passed"}, scripts={}, native={})
            for job in check_reach.JOBS:
                (Path(temp) / f"{job}.json").write_text(json.dumps(data))
            with self.assertRaisesRegex(SystemExit, "lost"):
                check_reach.report(Path(temp))

    @patch.object(check_reach, "tracked", return_value=[])
    def test_the_two_mac_jobs_cover_the_tests_of_one_build(self, _tracked):
        tests = {"cpp": [], "python": ["acceptance"], "metal": [], "night": ["nightly"]}
        source = {"tests/a.cpp": ["python"], "tests/b.cpp": ["metal"]}
        inventories = {
            "macos-native": dict(tests=tests, results={"cpp": "passed", "metal": "not run"}, scripts={}, native=source),
            "macos-python": dict(tests=tests, results={"python": "passed"}, scripts={}, native=source,
                                 nightly=["Build / macos-native"]),
            "windows": dict(tests={}, results={}, scripts={}, native={}),
            "linux": dict(tests={}, results={}, scripts={}, native={}),
        }
        with tempfile.TemporaryDirectory() as temp:
            for job, data in inventories.items():
                (Path(temp) / f"{job}.json").write_text(json.dumps(data))
            table = io.StringIO()
            with redirect_stdout(table):
                check_reach.report(Path(temp))
        rows = dict(line.strip("| ").split(" | ") for line in table.getvalue().splitlines() if line.startswith("| `"))
        self.assertEqual(rows["`cpp`"], "Build / macos-native")
        self.assertEqual(rows["`python`"], "Build / macos-python, Local real model (Mac)")
        self.assertEqual(rows["`metal`"], "Local GPU (macos)")
        self.assertEqual(rows["`night`"], "Build / macos (nightly)")

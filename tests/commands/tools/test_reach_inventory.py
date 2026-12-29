"""Compare independent declarations with the rows in the Build summary."""

import io
import json
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest.mock import patch

from tools.ci import check_reach


class ReachInventoryTests(unittest.TestCase):
    @patch.object(check_reach, "tracked", return_value=[])
    def test_one_case_in_two_projects_does_not_cover_both_projects(self, _tracked):
        case = "shared.spec.ts:1:1 › shared case"
        first = f"[first] › {case}"
        other = f"[other] › {case}"

        def listing(command, **_kwargs):
            return first if "--project=first" in command else f"{first}\n{other}"

        with patch.object(check_reach.subprocess, "check_output", side_effect=listing):
            rows = check_reach.browser_suites([("views", "npx playwright test --project=first")])
        self.assertEqual(rows[f"web/test/{case}"], {"views"})
        self.assertEqual(rows["web Playwright project first"], {"views"})
        self.assertIn("web Playwright project other", rows)
        self.assertFalse(rows["web Playwright project other"])

    @patch.object(check_reach, "tracked", return_value=[])
    @patch.object(check_reach, "browser_cases", return_value=set())
    def test_browser_selector_keeps_quoted_alternatives_before_a_pipe(self, cases, _tracked):
        step = "npx playwright test --project=audio --grep 'first case|second case' | tee output"
        check_reach.browser_suites([("views", step)])
        cases.assert_called_with("web", ["--project=audio", "--grep", "first case|second case"])

    def test_node_files_must_match_the_workspace_test_command(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "package.json").write_text(json.dumps({
                "workspaces": ["client"], "scripts": {"test": "npm test --workspaces"},
            }))
            client = root / "client"
            (client / "test").mkdir(parents=True)
            (client / "package.json").write_text(json.dumps({
                "scripts": {"test": "esbuild test/*.node.ts --bundle && node --test out/*.mjs"},
            }))
            (client / "test/draw.node.ts").touch()
            (client / "lost.node.ts").touch()
            self.assertEqual(set(check_reach.node_files(root)), {"client/test/draw.node.ts"})

    @patch.object(check_reach, "tracked", return_value=[])
    def test_a_preset_missing_from_the_artifact_fails_and_stays_in_the_table(self, _tracked):
        config = json.loads(Path("CMakePresets.json").read_text())
        selected = {name: ["build"] for name, _ in check_reach.presets(config, [])}
        missing = next(iter(selected))
        del selected[missing]
        summary = io.StringIO()
        with tempfile.TemporaryDirectory() as folder, redirect_stdout(summary):
            for job in check_reach.JOBS:
                data = dict(tests={}, results={}, scripts={}, native={})
                if job == check_reach.COLLECTOR:
                    data["suites"] = selected
                if job == "sender":
                    data["tests"]["sparse"] = []
                    data["results"]["sparse"] = "passed"
                (Path(folder) / f"{job}.json").write_text(json.dumps(data))
            with self.assertRaisesRegex(SystemExit, missing):
                check_reach.report(Path(folder))
        self.assertIn(f"| `{missing}` | Unreached |", summary.getvalue())
        self.assertIn("| `sparse` | Build / sender |", summary.getvalue())

    def test_inventory_keeps_labels_without_build_paths(self):
        listing = {"tests": [{"name": "probe", "command": ["build/probe"], "properties": [
            {"name": "LABELS", "value": ["spark", "device"]},
            {"name": "WORKING_DIRECTORY", "value": "build"},
        ]}]}
        self.assertEqual(check_reach.registrations(listing), {"probe": ["device", "spark"]})

    def test_release_inventory_maps_a_driver_argument_to_its_registration(self):
        build = Path("release").resolve()
        listing = json.dumps({"tests": [
            {"name": "wrapped", "command": ["python", "driver.py", str(build / "reader")]},
            {"name": "direct"},
        ]})
        units = [("tests/reader.cpp", "reader"), ("tests/direct.cpp", "direct")]
        with (patch.object(check_reach.subprocess, "check_output", return_value=listing),
              patch.object(check_reach, "compilation_units", side_effect=[units, []]),
              patch.object(check_reach, "tracked", return_value=[src for src, _ in units]),
              patch.object(Path, "write_text") as save):
            check_reach.inventory(build, "release", True, Path("cpu"))
        self.assertEqual(json.loads(save.call_args.args[0])["native"], {
            "tests/reader.cpp": ["wrapped"], "tests/direct.cpp": ["direct"],
        })

    def test_a_target_without_a_registration_in_the_cpu_build_keeps_its_local_gate(self):
        listing = json.dumps({"tests": [{"name": "local"}, {"name": "hosted"}]})
        units = [("tests/local.cpp", "local"), ("tests/hosted.cpp", "hosted")]
        with (patch.object(check_reach.subprocess, "check_output", return_value=listing),
              patch.object(check_reach, "compilation_units", side_effect=[units, units]),
              patch.object(check_reach, "tracked", return_value=[src for src, _ in units]),
              patch.object(Path, "read_text", return_value=json.dumps({"tests": ["hosted"]})),
              patch.object(Path, "write_text") as save):
            check_reach.inventory(Path("release"), "release", True, Path("cpu"))
        self.assertEqual(json.loads(save.call_args.args[0])["native"], {"tests/local.cpp": ["local"]})

    def test_the_record_maps_a_source_of_an_example_project_to_its_registration(self):
        source = "examples/hello_world/tests/test_hello_world.cpp"
        with tempfile.TemporaryDirectory() as folder:
            temp = Path(folder).resolve()
            build, project = temp / "build", temp / "instruments/build/hello_world"
            listings = {}
            for tree, name, file in ((build, "core", "src/core/probe.cpp"), (project, "hello_world_tests", source)):
                tree.mkdir(parents=True)
                (tree / "compile_commands.json").write_text(json.dumps([
                    {"file": str(Path(file).resolve()), "command": f"cc -o CMakeFiles/{name}.dir/probe.o"}]))
                listings[tree] = json.dumps({"tests": [{"name": name, "command": [str(tree / name)]}]})
            environment = {"GITHUB_JOB": "windows", "RUNNER_TEMP": folder}
            with (patch.dict(check_reach.os.environ, environment),
                  patch.object(check_reach, "read_results", return_value={"core": ("passed", "")}),
                  patch.object(check_reach.subprocess, "check_output", side_effect=lambda command: listings[command[2]])):
                check_reach.record(build)
            saved = json.loads((temp / "windows.json").read_text())
        self.assertEqual(saved["native"], {"src/core/probe.cpp": ["core"], source: ["hello_world_tests"]})

    def test_a_disabled_test_cannot_have_a_lane(self):
        test = {"name": "absent", "properties": [{"name": "DISABLED", "value": True}]}
        with self.assertRaisesRegex(ValueError, "absent"):
            check_reach.registrations({"tests": [test]})

    def test_a_new_registration_is_missing_from_the_saved_list(self):
        from contextlib import chdir

        with tempfile.TemporaryDirectory() as tmp, chdir(tmp):
            Path("tools/ci").mkdir(parents=True)
            listing = {"tests": [{"name": "known"}]}
            with patch.object(check_reach.subprocess, "check_output", return_value=json.dumps(listing)):
                check_reach.inventory(Path("build"), "linux", True)
            listing["tests"].append({"name": "new_case"})
            with patch.object(check_reach.subprocess, "check_output", return_value=json.dumps(listing)):
                with self.assertRaisesRegex(SystemExit, "new_case"):
                    check_reach.inventory(Path("build"), "linux", False)

"""Check the report against declared product files, test registrations and execution counts."""

import json
import tempfile
import unittest
from contextlib import chdir, redirect_stdout
from io import StringIO
from pathlib import Path
from unittest.mock import patch

from tools.ci import report_test_runs as report


class TestFiles(unittest.TestCase):
    def test_only_registered_tests_account_for_product_files(self):
        files = {Path("src/core/jobs") / name for name in ("run.cpp", "load.cpp", "save.cpp")}
        registered = Path("src/core/jobs/tests/test_run.cpp")
        loose = Path("src/core/jobs/tests/test_save.cpp")
        inventory = {"tests": {"jobs": []}, "native": {str(registered): ["jobs"], str(loose): ["old"]},
                     "scripts": {}}
        tests = report.registrations(inventory)
        rows = dict(report.file_gaps(files, tests, files | {registered, loose}, complete=True))
        self.assertEqual(rows, {Path("src/core/jobs/load.cpp"): "No test file",
                                Path("src/core/jobs/save.cpp"): "Test file outside the registrations"})

    def test_missing_platform_leaves_the_registration_open(self):
        source = Path("src/core/jobs/run.cpp")
        test = Path("src/core/jobs/tests/test_run.cpp")
        rows = dict(report.file_gaps({source}, set(), {source, test}, complete=False))
        self.assertEqual(rows, {source: "Open case (incomplete registrations)"})

    def test_release_registration_applies_without_a_hosted_job(self):
        source = Path("src/core/jobs/run.cpp")
        test = Path("src/core/jobs/tests/test_run.cpp")
        with tempfile.TemporaryDirectory() as directory, chdir(directory), redirect_stdout(StringIO()):
            release = Path("tools/ci/ctest-release.gen.json")
            release.parent.mkdir(parents=True)
            release.write_text(json.dumps({"tests": {"jobs": ["device"]}, "native": {str(test): ["jobs"]}}))
            members = Path("members.txt")
            members.write_text(f"{source}\n")
            self.assertEqual(list(report.file_report([members], None, {source, test})), [])

    def test_package_tests_use_the_names_of_their_modules(self):
        files = {Path("sdk/python/caliper/_assets.py"), Path("sdk/js/client/replay.ts"),
                 Path("web/src/audio/player.ts")}
        tests = report.registrations({"tests": {}, "native": {}, "scripts": {}, "suites": {
            "sdk/python/tests/test_assets.py::test_names": ["Python"],
            "sdk/js/tests/replay.node.ts": ["Node"], "web/test/player.spec.ts:5:1 › audio": ["Browser"],
        }})
        self.assertEqual(list(report.file_gaps(files, tests, files | tests, complete=True)), [])

    def test_one_name_in_a_shared_test_folder_leaves_the_owner_open(self):
        files = {Path("web/src/page/main.ts"), Path("web/src/blueprint/main.ts")}
        tests = {Path("web/test/main.node.ts")}
        self.assertEqual(dict(report.file_gaps(files, tests, files | tests, complete=True)),
                         dict.fromkeys(files, "Open case (shared test name)"))

    def test_terminal_report_keeps_an_absent_input_separate_from_a_finding(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            members = root / "members.txt"
            members.write_text("src/core/jobs/run.cpp\nsrc/core/jobs/tests/test_run.cpp\nsrc/cli/parse.cpp\n")
            (root / "linux.json").write_text(json.dumps({
                "tests": {"jobs": []}, "native": {"src/core/jobs/tests/test_run.cpp": ["jobs"]}, "scripts": {},
            }))
            args = ["report", "--reach", directory, "--build", str(members)]
            with (patch("sys.argv", args), patch.object(report.check_reach, "tracked",
                  return_value=members.read_text().splitlines()), redirect_stdout(StringIO()) as output):
                self.assertIsNone(report.main())
        self.assertIn("Coverage gap: no report supplied", output.getvalue())
        self.assertIn("src/cli\n  No test file: src/cli/parse.cpp", output.getvalue())
        self.assertNotIn("run.cpp", output.getvalue())


class Coverage(unittest.TestCase):
    def test_native_definitions_combine_variants_and_exclude_test_code(self):
        file = Path("src/core/jobs/run.cpp")
        test = Path("src/core/jobs/tests/test_run.cpp")

        def function(name, line, count, source):
            return {"name": name, "count": count, "filenames": [str(source)],
                    "regions": [[line, 2, line, 42, count, 0, 0, 0]]}

        functions = [function("run<int>", 1, 0, file), function("run<float>", 1, 1, file),
                     function("save", 3, 0, file), function("diagnostic", 7, 0, test)]
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory, "report.json")
            path.write_text(json.dumps({"type": "llvm.coverage.json.export", "data": [{"functions": functions}]}))
            rows = list(report.coverage_report([path], {file, test}))
        self.assertEqual(rows, [(file, "No run: src/core/jobs/run.cpp:3:2 save")])

    def test_python_counts_body_statements_only(self):
        file = Path("sdk/python/caliper/_assets.py")
        functions = {"load": {"start_line": 2, "executed_lines": [3], "missing_lines": []},
                     "save": {"start_line": 5, "executed_lines": [], "missing_lines": [6]},
                     "": {"start_line": 1, "executed_lines": [], "missing_lines": [2]}}
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory, "report.json")
            path.write_text(json.dumps({"files": {str(file): {"functions": functions}}}))
            rows = list(report.coverage_report([path], {file}))
        self.assertEqual(rows, [(file, "No run: sdk/python/caliper/_assets.py:5 save")])

    def test_missing_report_identifies_the_gap(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory, "absent.json")
            with redirect_stdout(StringIO()) as output:
                self.assertEqual(list(report.coverage_report([path], set())), [])
        self.assertIn(f"Coverage gap: {path}", output.getvalue())

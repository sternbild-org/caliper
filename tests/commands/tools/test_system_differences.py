"""Exercise system differences with CTest names from two full builds."""

import io
import json
import tempfile
import unittest
from contextlib import chdir, redirect_stdout
from pathlib import Path
from unittest.mock import patch

from tools.ci import check_reach
from tools.registry import registry


class SystemDifferencesTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        (self.root / "registry").mkdir()

    def load(self, row):
        path = self.root / "registry/system_differences.toml"
        path.write_text("schema_version = 1\n" + row, encoding="utf-8")
        return registry.load_registry(self.root, "system_differences")

    row = """[[difference]]
behavior = "Image acquisition"
mac = "Request a drawable."
linux = "Acquire an image."
reason = "The two graphics interfaces use different requests."
tests = ["acquire"]
"""

    def test_a_blank_description_or_test_name_fails(self):
        for value in ("Image acquisition", "Request a drawable.", "Acquire an image.",
                      "The two graphics interfaces use different requests.", "acquire"):
            with self.subTest(value=value), self.assertRaisesRegex(ValueError, "nonempty"):
                self.load(self.row.replace(f'"{value}"', '" "'))

    def test_an_unknown_field_fails(self):
        with self.assertRaisesRegex(ValueError, "extra"):
            self.load(self.row + 'extra = "unused"\n')

    def test_an_empty_test_list_fails(self):
        with self.assertRaisesRegex(ValueError, "nonempty"):
            self.load(self.row.replace('["acquire"]', '[]'))

    def compare(self, row, mac, linux):
        self.load(row)
        with chdir(self.root), redirect_stdout(io.StringIO()):
            folder = Path("tools/ci")
            folder.mkdir(parents=True)
            release = {"tests": {name: [] for name in linux}, "native": {}}
            (folder / "ctest-release.gen.json").write_text(json.dumps(release))
            listing = json.dumps({"tests": [{"name": name} for name in mac]})
            with patch.object(check_reach.subprocess, "check_output", return_value=listing):
                check_reach.inventory(Path("build"), "macos", True)
                check_reach.inventory(Path("build"), "macos", False)

    def test_an_undeclared_test_on_one_system_fails(self):
        with self.assertRaisesRegex(SystemExit, "Linux only: acquire"):
            self.compare("", ["shared"], ["shared", "acquire"])

    def test_a_declared_test_on_one_system_passes(self):
        self.compare(self.row, ["shared"], ["shared", "acquire"])

    def test_a_test_on_neither_system_fails(self):
        with self.assertRaisesRegex(SystemExit, "Unknown test: acquire"):
            self.compare(self.row, ["shared"], ["shared"])

    def test_a_test_on_both_systems_fails(self):
        with self.assertRaisesRegex(SystemExit, "Both systems: acquire"):
            self.compare(self.row, ["acquire"], ["acquire"])

    def test_report_uses_full_registrations_even_when_the_jobs_omit_tests(self):
        self.load("")
        mac = {"tests": ["shared", "package"], "packaged": ["package"]}
        linux = {"tests": {"shared": []}, "native": {}}
        with (
            chdir(self.root),
            redirect_stdout(io.StringIO()),
            patch.object(check_reach, "full_inventories", return_value=(mac, linux)),
            patch.object(check_reach, "tracked", return_value=[]),
        ):
            Path("CMakePresets.json").write_text("{}")
            for job in check_reach.JOBS:
                tests = {"shared": []} if job == check_reach.COLLECTOR else {}
                data = {"tests": tests, "scripts": {}, "native": {}, "results": dict.fromkeys(tests, "passed")}
                Path(f"{job}.json").write_text(json.dumps(data))
            with self.assertRaisesRegex(SystemExit, "^Mac only: package$"):
                check_reach.report(self.root)

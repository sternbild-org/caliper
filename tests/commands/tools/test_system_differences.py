"""Exercise full CTest lists, the system declarations and the base of a change."""

import io
import json
import subprocess
import tempfile
import unittest
from contextlib import chdir, redirect_stdout
from pathlib import Path
from unittest.mock import patch

from tools.ci import check_reach
from tools.ci import system_differences as systems
from tools.docs import bound_tables
from tools.registry import registry


class SystemDifferencesTests(unittest.TestCase):
    row = """[[difference]]
behavior = "Image acquisition"
mac = "Request a drawable."
linux = "Acquire an image."
reason = "gpu-interface"
detail = "The two graphics interfaces use different requests."
shared = "common"
linux_tests = ["acquire"]
"""
    opened = '{ name = "acquire", system = "Linux", state = "open" }'

    def setUp(self):
        folder = self.enterContext(tempfile.TemporaryDirectory())
        self.root = Path(folder).resolve()
        (self.root / "registry").mkdir()
        (self.root / systems.OPEN.parent).mkdir(parents=True)
        self.declare("")
        self.write_open()

    def declare(self, row):
        path = self.root / "registry/system_differences.toml"
        path.write_text("schema_version = 1\n" + row)
        registry.load_registry(self.root, "system_differences")

    def write_open(self, *rows):
        (self.root / systems.OPEN).write_text("tests = [" + ", ".join(rows) + "]\n")

    def issues(self, mac=("common",), linux=("common", "acquire"), previous=None):
        return list(systems.system_issues(mac, linux, self.root, previous))

    def test_a_blank_description_or_test_name_fails(self):
        for value in ("Image acquisition", "Request a drawable.", "Acquire an image.",
                      "The two graphics interfaces use different requests.", "acquire"):
            with self.subTest(value=value), self.assertRaisesRegex(ValueError, "nonempty"):
                self.declare(self.row.replace(f'"{value}"', '" "'))

    def test_an_unknown_field_fails(self):
        with self.assertRaisesRegex(ValueError, "extra"):
            self.declare(self.row + 'extra = "unused"\n')

    def test_an_empty_test_list_fails(self):
        with self.assertRaisesRegex(ValueError, "nonempty"):
            self.declare(self.row.replace('["acquire"]', '[]'))

    def test_another_reason_fails_even_without_an_exclusive_test(self):
        with self.assertRaisesRegex(ValueError, "unknown reason"):
            self.declare(self.row.split("linux_tests")[0].replace("gpu-interface", "no-device"))

    def test_a_system_call_needs_a_shared_test(self):
        for reason in ("gpu-interface", "os-service"):
            with self.subTest(reason=reason), self.assertRaisesRegex(ValueError, "shared"):
                self.declare(self.row.replace("gpu-interface", reason).replace('shared = "common"', ""))

    def test_a_package_form_can_have_no_shared_test(self):
        self.declare(self.row.replace("gpu-interface", "package-form").replace('shared = "common"', ""))
        self.assertEqual(self.issues(), [])

    def test_a_shared_test_must_exist_on_both_systems(self):
        self.declare(self.row.replace('shared = "common"', 'shared = "missing"'))
        self.assertIn("both systems must register missing", self.issues()[0])

    def test_each_test_has_one_declaration(self):
        with self.assertRaisesRegex(ValueError, "duplicate test"):
            self.declare(self.row + 'mac_tests = ["acquire"]\n')

    def test_an_undeclared_test_on_either_system_fails(self):
        self.assertEqual(self.issues(mac=["common", "draw"]), ["macOS only: draw", "Linux only: acquire"])

    def test_a_declared_test_on_one_system_passes(self):
        self.declare(self.row)
        self.assertEqual(self.issues(), [])

    def test_a_test_on_neither_system_fails(self):
        self.declare(self.row)
        self.assertEqual(self.issues(linux=["common"]), ["Unknown test: acquire"])

    def test_a_declared_test_on_both_systems_fails(self):
        self.declare(self.row)
        self.assertEqual(self.issues(mac=["common", "acquire"]), ["Both systems: acquire"])

    def test_an_open_row_must_leave_after_a_port(self):
        self.write_open(self.opened)
        self.assertEqual(self.issues(mac=["common", "acquire"]), ["Both systems: acquire"])

    def test_an_open_row_must_leave_after_a_declaration(self):
        self.write_open(self.opened)
        self.declare(self.row)
        self.assertIn("remove acquire", self.issues()[0])

    def test_an_open_row_must_leave_after_removal(self):
        self.write_open(self.opened)
        self.assertEqual(self.issues(linux=["common"]), ["Unknown test: acquire"])

    def test_an_open_row_must_name_the_system_with_the_test(self):
        self.write_open(self.opened.replace("Linux", "macOS"))
        self.assertIn("registered on Linux, listed on macOS", self.issues()[0])

    def test_only_distinct_open_rows_are_valid(self):
        for rows in [(self.opened, self.opened), (self.opened.replace("open", "closed"),),
                     (self.opened.replace("Linux", "other"),), ('{ name = "acquire" }',)]:
            self.write_open(*rows)
            with self.subTest(rows=rows), self.assertRaises(ValueError):
                self.issues()

    def test_a_removed_name_cannot_offset_an_addition_or_change_of_system(self):
        self.write_open(self.opened)
        for prior in ({}, {"other": "Linux"}, {"acquire": "macOS"}):
            with self.subTest(prior=prior):
                self.assertIn("new open difference on Linux: acquire", self.issues(previous=prior)[0])

    def test_the_base_list_allows_only_its_own_rows_to_remain(self):
        def git(*args):
            subprocess.run(["git", *args], cwd=self.root, check=True)

        git("init", "-q")
        self.write_open(self.opened, self.opened.replace("acquire", "old"))
        git("add", str(systems.OPEN))
        git("-c", "user.name=Fixture", "-c", "user.email=fixture.invalid", "commit", "-qm", "Base")
        self.write_open(self.opened)
        prior = systems.base_tests(self.root, "HEAD")
        self.assertEqual(prior, {"old": "Linux", "acquire": "Linux"})
        self.assertEqual(self.issues(previous=prior), [])

    def test_a_missing_base_commit_cannot_start_a_new_list(self):
        with self.assertRaisesRegex(ValueError, "cannot find the base commit"):
            systems.base_tests(self.root, "absent")

    def test_the_page_follows_the_system_declaration(self):
        self.declare(self.row)
        table = bound_tables.read_table("systems behavior", self.root)
        page = bound_tables.render(table)
        self.declare(self.row.replace("Acquire an image.", "Acquire a new image."))
        with self.assertRaisesRegex(ValueError, "differs"):
            bound_tables.compare(page, bound_tables.read_table("systems behavior", self.root), True, None)

    def test_the_sensor_table_joins_the_channel_id_to_its_sources(self):
        header = self.root / "src/core/platform/system_feed.h"
        header.parent.mkdir(parents=True)
        header.write_text('inline constexpr Channel fan{"fan", "Fan", "rpm"};\n')
        self.declare(self.row + '[difference.channels]\nfan = { linux = "hwmon" }\n')
        table = bound_tables.read_table("systems channels", self.root)
        self.assertEqual(table.rows, [("fan", "Fan", "`rpm`", "hwmon", "—")])
        header.write_text('inline constexpr Channel cpu{"cpu", "CPU", "%"};\n')
        with self.assertRaisesRegex(ValueError, "declarations differ"):
            bound_tables.read_table("systems channels", self.root)

    def test_the_registration_table_changes_when_an_open_test_becomes_shared(self):
        self.write_open(self.opened)
        key = "systems registrations acquire"
        mac = {"tests": ["common"]}
        with patch.object(systems, "full_inventories", return_value=(mac, {}, {"common", "acquire"})):
            self.assertEqual(bound_tables.read_table(key, self.root).rows, [("acquire", "Linux")])
            self.write_open()
            mac["tests"].append("acquire")
            self.assertEqual(bound_tables.read_table(key, self.root).rows, [("acquire", "macOS and Linux")])

    def test_full_profiles_include_staged_and_compiler_tests(self):
        with chdir(self.root), redirect_stdout(io.StringIO()):
            Path("tools/ci/ctest-release.gen.json").write_text('{"tests":{"common": []}, "native":{}}')
            entries = [{"name": "common"}, {"name": "diagnostic"}]
            for profile in ("clang", "macos"):
                if profile == "macos":
                    entries.append({"name": "package", "properties": [{"name": "LABELS", "value": ["packaged"]}]})
                listing = json.dumps({"tests": entries})
                with patch.object(check_reach.subprocess, "check_output", return_value=listing):
                    check_reach.inventory(Path("build"), profile, True)
            self.assertEqual(systems.full_inventories()[0]["packaged"], ["package"])
            with self.assertRaisesRegex(SystemExit, "^macOS only: package$"):
                systems.check(self.root)

    def test_a_new_hosted_mac_registration_fails_before_the_report(self):
        inventory = {"tests": ["common", "package"], "packaged": ["package"]}
        (self.root / "tools/ci/ctest-macos.gen.json").write_text(json.dumps(inventory))
        listing = json.dumps({"tests": [{"name": "common"}, {"name": "new"}]})
        env = {"GITHUB_JOB": check_reach.COLLECTOR, "RUNNER_TEMP": str(self.root)}
        with (
            chdir(self.root),
            patch.dict(check_reach.os.environ, env),
            patch.object(check_reach.subprocess, "check_output", return_value=listing),
            patch.object(check_reach, "read_results", return_value={"common": ("passed", "")}),
            patch.object(check_reach, "compilation_units", return_value=[]),
            self.assertRaisesRegex(SystemExit, "^Stale Mac inventory: new$"),
        ):
            check_reach.record(Path("build"))

    def test_report_uses_full_registrations_even_when_the_jobs_omit_tests(self):
        mac = {"tests": ["shared", "package"], "packaged": ["package"]}
        linux = {"tests": {"shared": []}, "native": {}}
        with (
            chdir(self.root),
            redirect_stdout(io.StringIO()),
            patch.object(systems, "full_inventories", return_value=(mac, linux, {"shared"})),
            patch.object(check_reach, "tracked", return_value=[]),
        ):
            Path("CMakePresets.json").write_text("{}")
            for job in check_reach.JOBS:
                tests = {"shared": []} if job == check_reach.COLLECTOR else {}
                data = {"tests": tests, "scripts": {}, "native": {}, "results": dict.fromkeys(tests, "passed")}
                Path(f"{job}.json").write_text(json.dumps(data))
            with self.assertRaisesRegex(SystemExit, "^macOS only: package$"):
                check_reach.report(self.root)

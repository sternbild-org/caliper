"""Layer and test placement in small, isolated source trees."""

import sys
import tempfile
import unittest
from contextlib import chdir
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools" / "boundaries"))

import check_layout as layout

TABLE = """## Layers

| Layer | Holds | Can Use |
|---|---|---|
| `one` | Base | Nothing |
| `two` | App | Base |

| Folder | Holds | Can Use |
|---|---|---|
| `tools/` | Checks | Nothing |
"""


class Layers(unittest.TestCase):
    def test_only_the_layer_table_names_layers(self):
        self.assertEqual(layout.layers(TABLE), {"one", "two"})

    def test_missing_table_fails(self):
        with self.assertRaisesRegex(ValueError, "Layers table"):
            layout.layers("## Layers\n")

    def test_malformed_row_fails(self):
        with self.assertRaisesRegex(ValueError, "Layers row"):
            layout.layers(TABLE.replace("`one`", "one"))

    def test_missing_layer_fails(self):
        errors = list(layout.check_layers([Path("src/one/file.h")], layout.layers(TABLE)))
        self.assertIn("src/two/", errors.pop())

    def test_extra_layer_fails(self):
        files = [Path("src", name, "file.h") for name in ("one", "two", "other")]
        errors = list(layout.check_layers(files, layout.layers(TABLE)))
        self.assertIn("src/other/", errors.pop())


class TestLocations(unittest.TestCase):
    def check(self, files):
        with tempfile.TemporaryDirectory() as folder, chdir(folder):
            for name, text in files.items():
                path = Path(name)
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(text, encoding="utf-8")
            return list(layout.check_tests(set(map(Path, files)), {"core", "cli", "compute"}))

    def test_only_registered_adapters_have_module_tests(self):
        files = {f"src/compute/device/{name}/tests/a.cpp": 'TEST_CASE("a") {}'
                 for name in ("cuda", "unknown")}
        errors = self.check(files)
        self.assertEqual(len(errors), 1)
        self.assertIn("device/unknown/", errors[0])

    def test_cases_beside_their_modules_pass(self):
        for name in ("src/core/jobs/tests/a.cpp", "src/cli/tests/a.cpp",
                     "sdk/cpp/tests/a.cpp", "sdk/instrument/tests/a.cpp"):
            with self.subTest(name=name):
                self.assertEqual(self.check({name: 'TEST_CASE("a") {}'}), [])

    def test_a_single_module_can_have_platform_files(self):
        files = {"src/cli/platform/tools.cpp": "", "src/cli/tests/platform/test_cli_posix.cpp": 'TEST_CASE("a") {}'}
        self.assertEqual(self.check(files), [])

    def test_a_layer_with_modules_has_no_tests_folder_of_its_own(self):
        files = {"src/core/jobs/job.cpp": "", "src/core/tests/a.cpp": 'TEST_CASE("a") {}'}
        self.assertIn("src/core/tests/a.cpp", self.check(files).pop())

    def test_check_tool_can_run_on_this_tree(self):
        files = {"tools/check.py": 'parser.add_argument("--root")', "tests/commands/test_a.py": "def test_a(): pass",
                 "CMakeLists.txt": 'add_test(NAME tree COMMAND python "${CMAKE_SOURCE_DIR}/tools/check.py" --root .)'}
        self.assertEqual(self.check(files), [])
        # The same command on a script without the option is a test driver.
        files["tools/check.py"] = "main()"
        self.assertIn("tools/check.py", self.check(files).pop())

    def test_sdk_suites_pass(self):
        for name, code in [("sdk/python/tests/a.py", "def test_a(): pass"),
                           ("sdk/js/tests/a.spec.ts", "test('a', f)"),
                           ("web/test/a.spec.ts", "test('a', f)"),
                           ("web/test/a.node.ts", "import test from 'node:test'"),
                           ("web/wasm/test/a.mjs", "await chromium.launch()")]:
            with self.subTest(name=name):
                self.assertEqual(self.check({name: code}), [])

    def test_cross_module_cases_pass(self):
        for name in ("tests/commands/a.cpp", "tests/interface/a.mm", "tests/acceptance/a.py",
                     "tests/install/probe/run.cmake"):
            with self.subTest(name=name):
                code = {".py": "def test_a(): pass", ".cmake": "message(FATAL_ERROR bad)"}
                self.assertEqual(self.check({
                    name: code.get(Path(name).suffix, 'TEST_CASE("a") {}'),
                    "CMakeLists.txt": f'add_test(NAME probe COMMAND cmake -P "{name}")' if name.endswith(".cmake") else "",
                }), [])

    def test_example_module_passes(self):
        files = {"examples/demo/CMakeLists.txt": "",
                 "examples/demo/tests/a.cpp": 'TEST_CASE("demo") {}'}
        self.assertEqual(self.check(files), [])

    def test_shared_fixtures_and_runner_pass(self):
        files = {name: (ROOT / name).read_text() for name in (
            "tests/support/test_main.cpp", "tests/support/test_run_marker.cpp",
            "tests/support/test_wait.h", "tests/support/headless/browser.py", "tests/support/gfx/gfx_main.cpp",
        )}
        files["web/src/layers.js"] = "class Layers { test(value) { return this.mask & value.mask } }"
        files["tests/commands/test_a.py"] = "def test_a(): pass"
        self.assertEqual(self.check(files), [])

    def test_rust_inline_module_stays_with_its_code(self):
        code = '#[cfg(test)]\nmod checks { #[test] fn one() { assert_eq!("}", "}"); } #[test] fn two() {} }'
        self.assertIsNone(layout.case_kind(Path("src/lib.rs"), code, False))

    def test_rust_inline_module_does_not_hide_a_standalone_case(self):
        code = "#[cfg(test)] mod checks { #[test] fn one() {} }\n#[test] fn two() {}"
        self.assertIn("tools/lib.rs", self.check({"tools/lib.rs": code}).pop())

    def test_registered_runner_with_cases_in_other_sources_passes(self):
        files = {"tests/support/run.cpp": "int main() { doctest::Context ctx; return ctx.run(); }",
                 "tests/interface/pixels.cpp": 'TEST_CASE("pixels") {}',
                 "CMakeLists.txt": "add_executable(pixels tests/support/run.cpp tests/interface/pixels.cpp)\n"
                                   "add_test(NAME pixels COMMAND pixels)"}
        self.assertEqual(self.check(files), [])

    def test_runner_cannot_hide_a_case_in_support(self):
        name = "tests/support/run.cpp"
        self.assertIn(name, self.check({name: 'TEST_CASE("pixels") {}\nCALIPER_GPU_TEST_MAIN()'}).pop())

    def test_ctest_inventory_check_is_a_test(self):
        def files(name):
            return {name: 'execute_process(COMMAND "${CTEST}" --show-only=json-v1)',
                    "CMakeLists.txt": f"add_test(NAME inventory COMMAND cmake -P {name})"}
        self.assertEqual(self.check(files("src/core/cmake/tests/inventory.cmake")), [])
        self.assertIn("src/core/cmake/inventory.cmake", self.check(files("src/core/cmake/inventory.cmake")).pop())

    def test_case_beside_production_code_fails(self):
        for name, code in [("src/core/jobs/job.cpp", 'TEST_CASE("a") {}'),
                           ("sdk/python/caliper/a.py", "async def test_a(): pass"),
                           ("web/src/a.ts", "test('a', f)"),
                           ("tools/a.rs", "#[test]\nfn a() {}")]:
            with self.subTest(name=name):
                self.assertIn(name, self.check({name: code}).pop())

    def test_loose_test_fails(self):
        self.assertIn("tests/test_a.py", self.check({"tests/test_a.py": ""}).pop())

    def test_unknown_test_folder_fails(self):
        name = "tests/misc/a.node.ts"
        self.assertIn(name, self.check({name: "import test from 'node:test'"}).pop())

    def test_case_in_a_shared_header_fails(self):
        name = "tests/support/helper.h"
        self.assertIn(name, self.check({name: 'DOCTEST_TEST_CASE("a") {}'}).pop())

    def test_registered_driver_outside_tests_fails(self):
        name = "src/core/jobs/probe.cmake"
        files = {name: "", "src/core/jobs/CMakeLists.txt":
                 'add_test(NAME probe COMMAND cmake -P "${CMAKE_CURRENT_SOURCE_DIR}/probe.cmake")'}
        self.assertIn(name, self.check(files).pop())

    def test_standalone_native_case_fails_outside_a_module(self):
        files = {"tools/probe.cpp": "int main() { return 0; }",
                 "CMakeLists.txt": "add_executable(probe tools/probe.cpp)\nadd_test(NAME probe COMMAND probe)"}
        self.assertIn("tools/probe.cpp", self.check(files).pop())

    def test_native_suite_with_arguments_in_support_fails(self):
        name = "tests/support/probe.cpp"
        files = {name: "int main() { return 0; }", "CMakeLists.txt":
                 f"add_executable(probe_tests {name})\nadd_test(NAME run COMMAND probe_tests --read)"}
        self.assertIn(name, self.check(files).pop())

    def test_skip_notice_does_not_register_a_driver(self):
        command = 'add_test(NAME probe COMMAND cmake -E echo "Skipped: host.py is unavailable")'
        self.assertEqual(list(layout.registered_drivers(Path("CMakeLists.txt"), command)), [])

    def test_standalone_python_suites_in_support_fail(self):
        for name in ("tests/support/acceptance_install.py", "tests/support/e2e.py"):
            with self.subTest(name=name):
                self.assertIn(name, self.check({name: "main()"}).pop())

    def test_python_driver_in_support_fails(self):
        files = {"tests/support/example.py": "main()",
                 "tests/CMakeLists.txt": "add_test(NAME probe COMMAND python support/example.py)"}
        self.assertIn("tests/support/example.py", self.check(files).pop())

    def test_empty_test_inventory_fails(self):
        self.assertIn("No tracked test", self.check({}).pop())

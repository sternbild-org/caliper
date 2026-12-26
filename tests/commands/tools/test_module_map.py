"""Check source paths and inventory records without a configured build."""

import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools" / "navigation"))

import module_map as mapping


class ModuleMapTest(unittest.TestCase):
    def test_unconfigured_checkout_still_reports_layer_and_pages(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / ".clangd").write_text("CompileFlags:\n  CompilationDatabase: out\n")
            architecture = root / mapping.layout.ARCHITECTURE
            architecture.parent.mkdir(parents=True)
            architecture.write_text("## Layers\n| Layer | Holds | Can Use |\n|---|---|---|\n| `core` | A | B |\n")
            file = Path("src/core/jobs/job.cpp")
            (root / file).parent.mkdir(parents=True)
            (root / file).touch()
            (root / "docs/a.md").write_text("See `src/core/jobs/`.\n")
            (root / "docs/b.md").write_text("See src/core/jobs/job.cpp.\n")
            (root / "docs/c.md").write_text("```\nsrc/core/jobs/\n```\n")
            with patch.object(mapping, "members", return_value=[file]):
                modules, configured = mapping.module_map(root)
            row = mapping.select(modules, file).report(configured)
            self.assertEqual(row["layer"], "core")
            self.assertIsNone(row["targets"])
            self.assertEqual(row["pages"], ["docs/a.md", "docs/b.md"])

    def test_device_test_belongs_to_the_adapter(self):
        file = Path("src/compute/device/host/tests/test_segment.cpp")
        self.assertEqual(mapping.module_path(file, {"compute"}), Path("src/compute/device/host"))

    def test_shared_name_requires_the_layer_path(self):
        modules = {p: mapping.Module(p) for p in (Path("src/compute/live"), Path("src/runtime/live"))}
        with self.assertRaisesRegex(ValueError, "Ambiguous module"):
            mapping.select(modules, Path("live"))

    def test_target_and_test_names_can_differ(self):
        root = Path.cwd()
        module = mapping.Module(Path("src/core/jobs"))
        file = module.path / "tests/test_jobs.cpp"
        files = {file: module}
        owners = mapping.compile_targets(root, files, [{
            "directory": str(root / "out"), "file": str(Path("..") / file),
            "output": "src/core/jobs/CMakeFiles/jobs_tests.dir/test_jobs.cpp.o",
        }])
        inventory = {"backtraceGraph": {}, "tests": [{"name": "jobs.unit", "command": ["out/jobs_tests"]}]}
        mapping.add_ctest(root, root / "out", inventory, {module.path: module}, owners, files)
        self.assertEqual(module.targets, {"jobs_tests"})
        self.assertEqual(module.tests["jobs.unit"], r"ctest --test-dir out -R '^jobs\.unit$'")

    def test_unbuilt_test_executable_still_names_its_modules(self):
        # CTest reports no command until the executable exists. The registration files hold it.
        with tempfile.TemporaryDirectory() as folder:
            build = Path(folder).resolve() / "out"
            (build / "tests").mkdir(parents=True)
            (build / "CTestTestfile.cmake").write_text(
                'add_test([=[tool.check]=] "/usr/bin/python3" "a \\"b\\".py")\nsubdirs("tests")\nsubdirs("gone")\n')
            (build / "tests/CTestTestfile.cmake").write_text(f'add_test(net.unit "{build}/net_tests" "--fast")\n')
            self.assertEqual(mapping.registered_commands(build), {
                "tool.check": ["/usr/bin/python3", 'a "b".py'], "net.unit": [f"{build}/net_tests", "--fast"]})
            module = mapping.Module(Path("src/protocol/net"))
            inventory = {"backtraceGraph": {}, "tests": [{"name": "net.unit"}]}
            mapping.add_registered_commands(build, inventory["tests"])
            mapping.add_ctest(build.parent, build, inventory, {module.path: module}, {"net_tests": {module.path}}, {})
            self.assertIn("net.unit", module.tests)

    def test_registration_through_a_cmake_helper_needs_no_binary(self):
        root = Path.cwd()
        module = mapping.Module(Path("src/core/jobs"))
        graph = {"files": [str(root / "src/core/CMakeLists.txt"), str(root / module.path / "CMakeLists.txt")],
                 "nodes": [{"file": 0, "parent": 1}, {"file": 1}]}
        inventory = {"backtraceGraph": graph, "tests": [{"name": "jobs", "backtrace": 0}]}
        mapping.add_ctest(root, root / "out", inventory, {module.path: module}, {}, {})
        self.assertIn("jobs", module.tests)

    def test_source_tests_have_commands_without_ctest(self):
        modules = {path: mapping.Module(path) for path in map(Path, ("sdk/python", "sdk/js", "web"))}
        names = ("sdk/python/tests/test_net.py", "sdk/js/tests/replay.spec.ts", "sdk/js/tests/replay.node.ts",
                 "web/test/scenes.spec.ts")
        files = {Path(name): modules[mapping.module_path(Path(name), set())] for name in names}
        mapping.source_tests(files, modules)
        self.assertEqual(modules[Path("sdk/python")].tests, {
            names[0]: "PYTHONPATH=sdk/python python3 -m pytest -q sdk/python/tests/test_net.py"})
        # Each npm workspace runs its own suites. The Node tests of one workspace have one command.
        self.assertEqual(modules[Path("sdk/js")].tests, {
            names[1]: "npm run test:browser -w sdk/js -- tests/replay.spec.ts", names[2]: "npm test -w sdk/js"})
        self.assertEqual(modules[Path("web")].tests, {
            names[3]: "npm run test:browser -w web -- test/scenes.spec.ts"})

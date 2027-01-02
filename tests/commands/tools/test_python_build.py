"""Cross-check the wheel, standalone sender and desktop installation against their declarations."""

import re
import tomllib
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
PYTHON = "cmake/CaliperPython.cmake"
SENDER = "sdk/python/netio/CMakeLists.txt"
MODULES = "sdk/python/CMakeLists.txt"
HOST = "src/runtime/embed/python.cmake"
OWNER = "pyproject.toml"


def read(name):
    return (ROOT / name).read_text(encoding="utf-8")


def field(pattern, text):
    value, = re.findall(pattern, text)
    return value


class PythonBuildInputs(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        manifest = tomllib.loads(read(OWNER))
        cls.project = manifest["project"]
        cls.wheel = manifest["tool"]["scikit-build"]
        cls.minimum = cls.project["requires-python"].removeprefix(">=")
        cls.sidecar = tomllib.loads(read("src/agent/sidecar/pyproject.toml"))["project"]

    def test_private_environment_supplies_the_base_sdk_dependencies(self):
        # The private interpreter also needs the sidecar packages. Its own lock selects those versions.
        self.assertLessEqual(set(self.project["dependencies"]), set(self.sidecar["dependencies"]), OWNER)

    def test_installers_and_wheel_tags_use_the_private_interpreter(self):
        owner = "src/agent/sidecar/pyproject.toml requires-python"
        version = self.sidecar["requires-python"].split(",")[0].removeprefix(">=")
        self.assertEqual(version, self.minimum, OWNER)
        versions = re.findall(r"\bvenv (?:--managed-python )?--python ([\d.]+)", read("tools/package/install.sh"))
        self.assertEqual(set(versions), {version}, owner)
        mac = field(r'(?m)^INSTALL_PYTHON = "([^"]+)"', read("tools/package/package_macos.py"))
        self.assertEqual(mac, version, owner)
        tag = "cp" + version.replace(".", "")
        self.assertIn(f'"{tag}"', read("tools/package/package_linux.py"), owner)
        self.assertIn(f"Creates a Python {version} environment", read("src/cli/cli_setup.cpp"), owner)

    def test_wheel_and_sender_discover_the_same_nanobind_for_the_selected_python(self):
        def discovery(text):
            return field(r"(?s)(find_package\(Python .*?find_package\(nanobind CONFIG REQUIRED\))", text)
        root = discovery(read(PYTHON))
        self.assertEqual(field(r"find_package\(Python (\S+)", root), self.minimum, OWNER)
        self.assertEqual(discovery(read(SENDER)), root, PYTHON)
        floor = field(r"cmake_minimum_required\(VERSION (\d+\.\d+)", read("CMakeLists.txt"))
        self.assertIn(f"cmake_minimum_required(VERSION {floor})", read(SENDER), "CMakeLists.txt")

    def test_sender_builder_picks_up_the_standalone_target(self):
        tool = read("tools/package/build_netio.py")
        config = read(SENDER)
        profile = field(r"set\(CMAKE_BUILD_TYPE (\w+)\)", config)
        self.assertIn(f'"-DCMAKE_BUILD_TYPE={profile}"', tool, SENDER)
        module, folder = field(r"set_target_properties\((\w+) PROPERTIES LIBRARY_OUTPUT_DIRECTORY "
                               r"\$\{CMAKE_BINARY_DIR\}/(\w+)\)", config)
        self.assertIn(f'os.path.join(build, "{folder}", "{module}*")', tool, SENDER)

    def test_wheel_targets_have_one_install_rule_in_the_selected_component(self):
        component, = self.wheel["install"]["components"]
        rules = read(PYTHON) + read(MODULES) + read(HOST)
        targets = re.findall(r"install\(TARGETS (\S+)", rules)
        self.assertCountEqual(targets, self.wheel["build"]["targets"], OWNER)
        for rule in re.findall(r"install\(([^)]+)\)", rules):
            self.assertEqual(field(r"COMPONENT (\S+)", rule), component, OWNER)
        self.assertEqual(field(r"--component (\w+)", read("tools/package/py_stage.sh")), component, OWNER)
        self.assertEqual(field(r"--component (\w+) --prefix .*sdk/python", read(".github/workflows/build.yml")),
                         component, OWNER)

    def test_extension_exports_match_each_nanobind_entry_point(self):
        # Linux uses an export map. The Mac linker takes the Mach-O symbol with a leading underscore.
        for path, sources in ((MODULES, ("_live.cpp", "_producer_binding.inc")),
                              (HOST, ("_native.mm",)), ("sdk/python/netio/module.cmake", ("_netio.cpp",))):
            config = read(path)
            for source in sources:
                owner = f"sdk/python/src/{source}"
                name = field(r"NB_MODULE\((\w+),", read(owner))
                with self.subTest(module=name):
                    self.assertIn(name, self.wheel["build"]["targets"], OWNER)
                    self.assertIn(f"nanobind_add_module({name} ", config, owner)
                    self.assertIn(f'target_link_options({name} PRIVATE "LINKER:-exported_symbol,_PyInit_{name}")',
                                  config, owner)
                    if path == MODULES:
                        self.assertIn(f"global: PyInit_{name}; local:", config, owner)

    def test_ci_looks_for_extensions_under_the_cmake_output_directory(self):
        folder = field(r"set\(CALIPER_PYTHON_SUBDIR (\S+)\)", read(PYTHON))
        jobs = read(".github/workflows/build.yml")
        self.assertIn('LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/${CALIPER_PYTHON_SUBDIR}"', read(HOST), PYTHON)
        for build in ("cmake-build-python", "$SENDER_BUILD_DIR", "$BUILD_DIR"):
            self.assertIn(f"{build}/{folder}", jobs, PYTHON)

    def test_viewer_lookup_uses_the_installed_executable(self):
        # The rule starts with the package folder, as a plain name or as a quoted CMake variable.
        viewer, folder = field(r'install\(TARGETS (\S+) RUNTIME DESTINATION "?[^/\s]+/([^"\s]+)', read(HOST))
        package, = self.wheel["wheel"]["packages"]
        self.assertIn(f'Path(__file__).parent / "{folder}" / "{viewer}"', read(f"{package}/live.py"), HOST)

    def test_source_distribution_has_the_tables_that_cmake_installs(self):
        sources = re.findall(r"install\(FILES\s+\$\{CMAKE_SOURCE_DIR\}/(\S+)", read(PYTHON))
        self.assertTrue(sources, PYTHON)
        self.assertLessEqual(set(sources), set(self.wheel["sdist"]["include"]), PYTHON)

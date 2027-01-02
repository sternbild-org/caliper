"""CMake membership follows the includes of target sources in a private tree."""

import re
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools" / "ci"))
from check_cmake_membership import missing


class MembershipTest(unittest.TestCase):
    def test_only_target_sources_own_headers(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            sources = {
                "tests/main.cpp": '#include "core/module.h"',
                "src/core/module.h": '#include "detail.h"',
                "src/core/detail.h": "",
                "src/other/module.h": '#include "unused.h"',
                "src/other/unused.h": '#include "module.h"',
            }
            for name, text in sources.items():
                (root / name).parent.mkdir(exist_ok=True, parents=True)
                (root / name).write_text(text)
            self.assertEqual(missing({Path("tests/main.cpp")}, set(map(Path, sources)), root),
                             [Path("src/other/module.h"), Path("src/other/unused.h")])

    def test_translation_unit_needs_its_own_target(self):
        with tempfile.TemporaryDirectory() as folder:
            main = Path("src/main.cpp")
            (Path(folder) / "src").mkdir()
            (Path(folder) / main).write_text('#include "other.cpp"')
            other = Path("src/other.cpp")
            self.assertEqual(missing({main}, {main, other}, Path(folder)), [other])


class PlatformInputsTest(unittest.TestCase):
    """Check the shared inputs even on hosts that cannot configure these targets."""

    @staticmethod
    def source(name):
        text = (Path(__file__).resolve().parents[3] / name).read_text(encoding="utf-8")
        return re.sub(r"#[^\n]*", "", text) if name.endswith((".cmake", ".txt")) else text

    def test_graphics_core_is_shared_with_the_browser(self):
        owner = "src/compute/targets.cmake"
        target, = re.findall(r"add_library\(caliper_gfx STATIC([^)]+)\)", self.source(owner))
        # The two targets select different backends for the same graphics core.
        core, = [path for path in target.split() if not path.endswith("_backend.cpp")]
        browser, = re.findall(r"add_library\(caliper_view_layer STATIC([^)]+)\)", self.source("web/wasm/CMakeLists.txt"))
        self.assertIn("${CALIPER_ROOT}/" + core, browser.split(), owner)

    def test_imgui_uses_the_same_vulkan_loader_on_both_platforms(self):
        owner = "CMakeLists.txt"

        def loader(path):
            backend, = re.findall(r"target_compile_definitions\(caliper_vulkan_backend\s+([^)]+)\)", self.source(path))
            return [flag for flag in backend.split() if flag.startswith("IMGUI_IMPL_VULKAN_")]

        self.assertTrue(loader(owner), owner)
        self.assertEqual(loader("src/runtime/renderer/CMakeLists.txt"), loader(owner), owner)

    def test_mac_libraries_find_their_neighbors_before_and_after_install(self):
        owner = "sdk/cpp/CMakeLists.txt"
        apple, = re.findall(r"if\(APPLE\)\s*set_target_properties\(caliper_cpp PROPERTIES([^)]+)\)", self.source(owner))
        shared = self.source("sdk/cpp/producer_and_tests.cmake")
        for key in ("BUILD_RPATH", "INSTALL_RPATH"):
            pattern = rf'\b{key}\s+"([^"]+)"'
            path, = re.findall(pattern, apple)
            self.assertEqual(re.findall(pattern, shared), [path], owner)

    def test_producer_exports_are_exactly_the_symbols_the_loader_needs(self):
        owner = "sdk/cpp/producer_and_tests.cmake"
        exports, = re.findall(r"set\(_producer_symbols\s+([^)]+)\)", self.source(owner))
        loader = self.source("sdk/cpp/src/platform/producer_mac.cpp")
        self.assertCountEqual(re.findall(r'sym\("([^"]+)"', loader), exports.split(), owner)

    def test_mac_clients_link_the_public_producer_frameworks(self):
        owner = "src/compute/producer/CMakeLists.txt"

        def frameworks(path, target, scope):
            link, = re.findall(rf"target_link_libraries\({target}\s+{scope}\s+([^)]*-framework[^)]*)\)",
                               self.source(path))
            return re.findall(r'"-framework ([^"]+)"', link)

        expected = frameworks(owner, "caliper_producer", "PUBLIC")
        self.assertTrue(expected, owner)
        self.assertCountEqual(frameworks("sdk/cpp/producer_and_tests.cmake", "caliper_producer_shared", "PRIVATE"),
                              expected, owner)
        self.assertCountEqual(frameworks("sdk/python/CMakeLists.txt", "_producer", "PRIVATE"), expected, owner)

    def test_mnist_needs_the_same_producer_in_either_target_order(self):
        owner = "sdk/cpp/producer_and_tests.cmake"
        target, dependency = re.search(r"if\(TARGET (\w+)\)\s*add_dependencies\(\1 (\w+)\)",
                                       self.source(owner)).groups()
        example = self.source("examples/mnist/CMakeLists.txt")
        self.assertRegex(example, rf"if\(APPLE AND TARGET {dependency}\)\s*add_dependencies\({target} {dependency}\)",
                         owner)


if __name__ == "__main__":
    unittest.main()

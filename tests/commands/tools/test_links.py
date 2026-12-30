"""Check the native layer rules on graphs and replies from the host CMake."""

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from tools.boundaries.links import check


class LinkTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.build = self.root / "build"
        query = self.build / ".cmake/api/v1/query"
        query.mkdir(parents=True)
        self.tools = Path(check.__file__).parent
        shutil.copy(self.tools / "CMakeGraphVizOptions.cmake", self.build)
        for name in ("cache-v2", "codemodel-v2"):
            (query / name).touch()

    def configure(self, declarations="", order="first last"):
        for name in ("src/first/a.c", "src/first/tests/unit.c", "src/last/b.c",
                     "tests/support/main.c", "tests/cross.c", "sdk/bridge.c"):
            file = self.root / name
            file.parent.mkdir(parents=True, exist_ok=True)
            file.touch()
        (self.root / "CMakeLists.txt").write_text(f"""
cmake_minimum_required(VERSION 3.20)
project(links C)
set(CALIPER_TOP_LAYER last CACHE STRING "Last layer")
set_property(CACHE CALIPER_TOP_LAYER PROPERTY STRINGS {order})
add_library(late STATIC src/last/b.c)
add_library(early STATIC src/first/a.c)
target_link_libraries(late PRIVATE early)
{declarations}
""")
        subprocess.run(["cmake", "-G", "Ninja", "-S", self.root, "-B", self.build,
                        f"-DCMAKE_PROJECT_TOP_LEVEL_INCLUDES={self.tools / 'project_targets.cmake'}",
                        f"--graphviz={self.build / 'links.dot'}"], check=True, stdout=subprocess.DEVNULL)

    def findings(self):
        return list(check.scan(self.build))

    def test_permitted_links_and_build_order(self):
        self.configure("""
add_executable(cross tests/cross.c src/first/a.c)
target_link_libraries(cross PRIVATE late)
add_library(mixed STATIC src/first/a.c src/last/b.c)
target_link_libraries(mixed PRIVATE late)
add_custom_target(generate)
add_dependencies(generate late)
target_link_libraries(early PRIVATE $<$<BOOL:0>:late>)
""")
        self.assertEqual(self.findings(), [])

    def test_direct_link_closes_static_cycle(self):
        # CMake can give early no dependencies at all in this cycle.
        self.configure("target_link_libraries(early PRIVATE late)")
        self.assertEqual(self.findings(), [("early", "(first) -> late (last)")])

    def test_generator_expression_in_module_test(self):
        self.configure("""
add_executable(unit src/first/tests/unit.c tests/support/main.c)
target_link_libraries(unit PRIVATE $<$<BOOL:1>:late>)
""")
        self.assertEqual(self.findings(), [("unit", "(first) -> late (last)")])

    def test_interface_without_sources_links_an_alias(self):
        self.configure("""
add_library(alias ALIAS late)
add_library(facade INTERFACE)
target_link_libraries(facade INTERFACE alias)
target_link_libraries(early PRIVATE facade)
""")
        self.assertIn("facade", [name for name, _ in self.findings()])
        with patch.dict(check.OUTSIDE, {"facade": "Header interface"}):
            self.assertEqual(self.findings(), [("early", "(first) -> facade -> late (last)")])

    def test_outside_target_needs_a_reason(self):
        self.configure("add_library(bridge STATIC sdk/bridge.c)")
        self.assertEqual([name for name, _ in self.findings()], ["bridge"])
        with patch.dict(check.OUTSIDE, {"bridge": "Library of the example"}):
            self.assertEqual(self.findings(), [])

    def test_outside_target_cannot_hide_a_link(self):
        self.configure("""
add_library(bridge STATIC sdk/bridge.c)
target_link_libraries(bridge PRIVATE late)
target_link_libraries(early PRIVATE bridge)
""")
        with patch.dict(check.OUTSIDE, {"bridge": "Library of the example"}):
            self.assertEqual(self.findings(), [("early", "(first) -> bridge -> late (last)")])

    def test_build_order_cannot_hide_a_link(self):
        self.configure("""
add_library(order_first STATIC src/first/a.c)
add_dependencies(order_first late)
target_link_libraries(order_first PRIVATE late)
add_library(link_first STATIC src/first/a.c)
target_link_libraries(link_first PRIVATE late)
add_dependencies(link_first late)
""")
        self.assertCountEqual(self.findings(), [
            ("order_first", "(first) -> late (last)"),
            ("link_first", "(first) -> late (last)"),
        ])

    def test_object_sources_links_and_build_order(self):
        self.configure("""
add_library(objects OBJECT src/last/b.c)
add_library(copy STATIC src/first/a.c $<TARGET_OBJECTS:objects>)
add_library(ordered_copy STATIC src/first/a.c $<TARGET_OBJECTS:objects>)
add_dependencies(ordered_copy objects)
add_library(link STATIC src/first/a.c)
target_link_libraries(link PRIVATE objects)
add_dependencies(early objects)
""")
        self.assertCountEqual(self.findings(), [
            ("copy", "(first) -> objects (last)"),
            ("ordered_copy", "(first) -> objects (last)"),
            ("early", "(first) -> objects (last)"),
            ("link", "(first) -> objects (last)"),
        ])

    def test_imported_interface_cannot_hide_a_link(self):
        self.configure("""
add_library(ext INTERFACE IMPORTED)
target_link_libraries(ext INTERFACE late)
target_link_libraries(early PRIVATE ext system_library)
""")
        self.assertEqual(self.findings(), [("early", "(first) -> ext -> late (last)")])

    def test_missing_reply_or_graph_and_empty_graph(self):
        self.assertIn("reply", self.findings()[0][1])
        self.configure()
        graph = self.build / "links.dot"
        inventory = self.build / "project-targets.tsv"
        saved = inventory.read_bytes()
        inventory.unlink()
        self.assertIn(inventory.name, self.findings()[0][1])
        inventory.write_bytes(saved)
        graph.unlink()
        self.assertIn("links.dot", self.findings()[0][1])
        graph.write_text("digraph empty {}")
        self.assertIn("No target links", self.findings()[0][1])

    def test_empty_order(self):
        self.configure(order='""')
        self.assertIn("CALIPER_TOP_LAYER", self.findings()[0][1])


if __name__ == "__main__":
    unittest.main()

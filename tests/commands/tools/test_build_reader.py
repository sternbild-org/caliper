"""Check how build declarations supply facts to the documentation tables."""

import json
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.readers import build


class BuildReader(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def test_preset_inherits_the_first_parent_and_applies_local_overrides(self):
        source = self.root / "CMakePresets.json"
        presets = [
            {"name": "one", "hidden": True, "generator": "Ninja", "binaryDir": "${sourceDir}/out",
             "cacheVariables": {"CMAKE_BUILD_TYPE": "Debug", "A": "ON", "B": "ON"}},
            {"name": "two", "hidden": True, "cacheVariables": {"A": "OFF", "C": "ON"}},
            {"name": "base", "hidden": True, "inherits": ["one", "two"]},
            {"name": "local", "inherits": "base", "cacheVariables": {"B": "OFF", "C": None}},
        ]
        source.write_text(json.dumps({"configurePresets": presets}))
        self.assertEqual(build.read("presets", self.root).rows,
                         [("local", "Ninja", "out", "Debug", "A=ON, B=OFF")])
        presets[0]["cacheVariables"]["A"] = "OFF"
        source.write_text(json.dumps({"configurePresets": presets}))
        self.assertEqual(build.read("presets", self.root).rows[0][-1], "A=OFF, B=OFF")

    def test_preset_cycle_has_no_resolved_values(self):
        presets = [{"name": "a", "inherits": "b"}, {"name": "b", "inherits": "a"}]
        (self.root / "CMakePresets.json").write_text(json.dumps({"configurePresets": presets}))
        with self.assertRaisesRegex(ValueError, "cycle"):
            build.read("presets", self.root)

    def test_application_files_follow_the_executable_declaration(self):
        (self.root / "CMakeLists.txt").write_text("""
# add_executable(caliper src/app/application/old.cpp)
add_executable(helper src/app/application/helper.cpp)
add_executable(caliper
    src/app/main.cpp
    "src/app/application/window.h"
    src/app/application/frame.cpp)
""")
        self.assertEqual(build.read("application", self.root).rows, [("window.h",), ("frame.cpp",)])

    def test_instrument_arguments_follow_the_keyword_groups(self):
        source = self.root / "sdk/instrument/cmake/CaliperAddInstrument.cmake"
        source.parent.mkdir(parents=True)
        source.write_text('cmake_parse_arguments(PARSE_ARGV 1 arg "FLAG" "ONE;TWO" "MANY")')
        self.assertEqual(build.read("instrument arguments", self.root).rows,
                         [("FLAG",), ("ONE",), ("TWO",), ("MANY",)])

    def test_installation_follows_each_artifact_and_its_component(self):
        source = self.root / "cmake/CaliperEmbed.cmake"
        source.parent.mkdir()
        source.write_text("""
set_target_properties(view PROPERTIES OUTPUT_NAME canvas EXPORT_NAME View)
install(TARGETS view EXPORT ViewTargets
    LIBRARY DESTINATION libs COMPONENT embed OPTIONAL
    ARCHIVE DESTINATION dev COMPONENT headers
    RUNTIME DESTINATION bin COMPONENT embed)
install(EXPORT ViewTargets NAMESPACE V:: DESTINATION configs COMPONENT embed)
install(FILES src/view.h src/core.h DESTINATION include COMPONENT embed)
""")
        self.assertEqual(build.read("embed installation", self.root).rows, [
            ("libs/", "LIBRARY OPTIONAL", "canvas"),
            ("bin/", "RUNTIME", "canvas"),
            ("configs/", "EXPORT", "ViewTargets.cmake"),
            ("include/", "FILES", "view.h, core.h"),
        ])

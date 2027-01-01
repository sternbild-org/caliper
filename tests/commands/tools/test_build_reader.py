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

    def test_application_bundles_follow_manifest_order(self):
        source = self.root / "sdk/js/package.json"
        source.parent.mkdir(parents=True)
        entries = {"viewer": "index.ts", "chart": "plots/chart.ts"}
        source.write_text(json.dumps({"appEntryPoints": entries}))
        self.assertEqual(build.read("application bundles", self.root).rows,
                         [("viewer", "index.ts"), ("chart", "plots/chart.ts")])

    def test_build_defaults_require_top_level_literal_declarations(self):
        path = self.root / "CMakeLists.txt"
        path.write_text("""
            if(APPLE)
              foreach(target IN LISTS targets)
                option(NESTED "Nested" ON)
              endforeach()
              set(LOCAL 1 CACHE STRING "Local")
            endif()
            function(configure)
              option(PRIVATE "Private" ON)
            endfunction()
            option(COMPUTED "Platform" ${platform})
            option(PUBLIC "Build (public)" OFF)
            set(FILES a.cpp b.cpp)
            set(FOLDER "${root}/bin" CACHE PATH "Output folder")
            set(TOOL "" CACHE FILEPATH "Tool")
        """)
        self.assertEqual(list(build.declarations(path, "option")), [("PUBLIC", "OFF")])
        self.assertEqual(list(build.declarations(path, "set")), [("TOOL", "")])

"""Tests for tools/colors/shared_colors.py."""

import re
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO))

from tools.boundaries import native_source  # noqa: E402
from tools.colors import shared_colors  # noqa: E402


def stage_managed_tree(dst_root: Path) -> None:
    rels = [
        shared_colors.SOURCE_REL,
        shared_colors.STERNBILD_CMAKE_REL,
        *(rel for rel, _ in shared_colors.FULL_TARGETS),
        *(rel for rel, _, _, _ in shared_colors.BLOCK_TARGETS),
    ]
    for rel in rels:
        dst = dst_root / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(REPO / rel, dst)


class SharedColorsTest(unittest.TestCase):
    def test_theme_color_purpose(self):
        data = shared_colors.load_definitions(REPO)
        output = shared_colors.render_sternbild_theme_colors_inc(data)
        self.assertEqual(output.splitlines()[0], "// The interface uses these theme colors for controls and plots.")

    def test_repository_matches_source(self):
        self.assertEqual(shared_colors.check_files(REPO), [])
        self.assertEqual(shared_colors.main(["--root", str(REPO), "--check"]), 0)

    def test_ui_colormap_names_match_shared_ids(self):
        source = REPO / "src/runtime/interface_engine/ui_colormap.cpp"
        text = native_source.strip_comments(source.read_text(encoding="utf-8"))
        names = re.search(r"\bkUiColormapNames\[\]\s*=\s*\{([^}]*)\}", text)
        if names is None:
            self.fail("Missing kUiColormapNames declaration")
        entries = shared_colors.load_definitions(REPO)["colormaps"]["entries"]
        self.assertEqual(
            [(entry["id"], entry["name"]) for entry in entries],
            list(enumerate(native_source.STRING_LITERAL.findall(names[1]))),
            shared_colors.SOURCE_REL,
        )

    def test_tensor_bridge_colormap_ids_match_the_catalog(self):
        path = REPO / "sdk/instrument/include/caliper/services/tensor_bridge_v1.h"
        text = native_source.strip_comments(path.read_text(encoding="utf-8"))
        entries = shared_colors.load_definitions(REPO)["colormaps"]["entries"]
        ids = {entry["name"]: entry["id"] for entry in entries}
        bridge = re.findall(r"\bCALIPER_CMAP_(\w+)\s*=\s*(\d+)", text)
        self.assertTrue(bridge, path)
        for name, number in bridge:
            self.assertEqual(int(number), ids.get(name.lower()), f"{name} differs from {shared_colors.SOURCE_REL}")

    def test_default_class_color_matches_the_scene_palette(self):
        theme = shared_colors.load_definitions(REPO)["theme"]
        rgba, = (color["rgba"] for color in theme["untokenized"] if color["name"] == "flat_point")
        bits = int.from_bytes(bytes(rgba), "little")
        pieces = REPO / "src/compute/programs/library/pieces"
        for piece, name in (("points", "POINT_DEFAULT"), ("boxes", "BOX_DEFAULT")):
            path = pieces / piece / "1/derive.wgsl"
            text = native_source.strip_comments(path.read_text(encoding="utf-8"))
            value, = re.findall(rf"^const {name}: u32 = (0x[\da-fA-F]+)u;", text, re.M)
            self.assertEqual(int(value, 16), bits, f"{name} differs from flat_point in {shared_colors.SOURCE_REL}")

    def test_write_is_idempotent(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            stage_managed_tree(root)
            self.assertEqual(shared_colors.write_files(root), [])
            self.assertEqual(shared_colors.check_files(root), [])

    def test_cpp_drift_fails_and_write_repairs(self):
        for rel in (
            "src/core/blueprint/colormaps.cpp",
            "src/gpu/colormaps/colormap_coeffs.h",
            "src/gpu/colormaps/colormap_tables.h",
            "src/runtime/ui/sternbild_theme_colors.inc",
            "src/runtime/scene/scene_palette.h",
        ):
            with self.subTest(target=rel):
                with tempfile.TemporaryDirectory() as tmp:
                    root = Path(tmp)
                    stage_managed_tree(root)
                    target = root / rel
                    target.write_text(target.read_text(encoding="utf-8") + "// drift\n", encoding="utf-8")
                    issues = shared_colors.check_files(root)
                    self.assertEqual(len(issues), 1)
                    self.assertIn(rel, issues[0])
                    self.assertEqual(shared_colors.main(["--root", str(root), "--check"]), 1)
                    self.assertEqual(shared_colors.main(["--root", str(root), "--write"]), 0)
                    self.assertEqual(shared_colors.check_files(root), [])

    def test_typescript_and_html_drift_fails_and_write_repairs(self):
        mutations = (
            ("sdk/js/colors/palette.gen.ts", "[18, 17, 15]", "[19, 17, 15]"),
            ("sdk/js/colors/colormaps.gen.ts", "'berlin'", "'berlyn'"),
            ("sdk/js/colors/colormaps.gen.ts", "103, 0, 31", "104, 0, 31"),
            ("web/src/page/index.html", "#201f1c", "#201f1d"),
            ("web/src/blueprint/index.html", "#201f1c", "#201f1d"),
        )
        for rel, old, new in mutations:
            with self.subTest(target=rel):
                with tempfile.TemporaryDirectory() as tmp:
                    root = Path(tmp)
                    stage_managed_tree(root)
                    target = root / rel
                    text = target.read_text(encoding="utf-8")
                    self.assertIn(old, text)
                    target.write_text(text.replace(old, new, 1), encoding="utf-8")
                    issues = shared_colors.check_files(root)
                    self.assertEqual(len(issues), 1)
                    self.assertIn(rel, issues[0])
                    self.assertEqual(shared_colors.main(["--root", str(root), "--check"]), 1)
                    self.assertEqual(shared_colors.main(["--root", str(root), "--write"]), 0)
                    self.assertEqual(shared_colors.check_files(root), [])

    def test_python_drift_fails_and_write_repairs(self):
        rel = "sdk/python/caliper/_colors_gen.py"
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            stage_managed_tree(root)
            target = root / rel
            text = target.read_text(encoding="utf-8")
            target.write_text(text.replace("'viridis': 0", "'viridis': 99", 1), encoding="utf-8")
            issues = shared_colors.check_files(root)
            self.assertEqual(len(issues), 1)
            self.assertIn(rel, issues[0])
            self.assertEqual(shared_colors.main(["--root", str(root), "--check"]), 1)
            self.assertEqual(shared_colors.main(["--root", str(root), "--write"]), 0)
            self.assertEqual(shared_colors.check_files(root), [])

    def test_sternbild_pin_drift_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            stage_managed_tree(root)
            cmake_file = root / shared_colors.STERNBILD_CMAKE_REL
            text = cmake_file.read_text(encoding="utf-8")
            cmake_file.write_text(text.replace("design-v2.1.0", "design-v9.9.9", 1), encoding="utf-8")
            issues = shared_colors.check_files(root)
            self.assertEqual(len(issues), 1)
            self.assertIn(shared_colors.STERNBILD_CMAKE_REL, issues[0])
            self.assertEqual(shared_colors.main(["--root", str(root), "--check"]), 1)


if __name__ == "__main__":
    unittest.main()

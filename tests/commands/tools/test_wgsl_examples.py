"""Check the shader sources and their declarations in the piece library."""

import tomllib
import unittest
from pathlib import Path

from tools.docs.example_checks import data
from tools.docs.readers.schemas import LIBRARY

ROOT = Path(__file__).resolve().parents[3]
EXAMPLES = "src/compute/programs/library/pieces/*/*/*.*"


def read_manifest(folder):
    return tomllib.loads((folder / "piece.toml").read_text(encoding="utf-8"))


class ShaderExamples(unittest.TestCase):
    def test_piece_files_and_pick_resources(self):
        folders = sorted({path.parent for path in ROOT.glob(EXAMPLES)})
        self.assertTrue(folders)
        for folder in folders:
            with self.subTest(piece=folder.relative_to(ROOT)):
                piece = read_manifest(folder)
                files = {path.stem: path.read_text(encoding="utf-8")
                         for path in folder.iterdir() if path.suffix in {".wgsl", ".luau"}}
                for stage in ("derive", "draw", "ui"):
                    if stage in piece:
                        self.assertTrue(files[stage].strip())
                data.check_blueprint({**piece, "files": files}, ROOT)
                pick = piece.get("draw", {}).get("pick")
                if pick:
                    self.assertIn(pick["resource"], {resource["id"] for resource in piece["resources"]})

    def test_shared_piece_titles(self):
        # Each version has its own hash, and the canonical manifest includes the titles.
        def titles(piece, section):
            manifest = read_manifest(ROOT / LIBRARY / piece / "1")
            return {field["name"]: field["title"] for field in manifest[section] if "title" in field}

        images = ("depth", "segmentation")
        for owner, copies, section, names in (
            ("image", images, "inputs", ("pose",)),
            ("image", images, "params", ("opacity", "placement", "fx", "fy", "cx", "cy", "plane", "convention")),
            ("lines", ("arrows", "frustum", "path"), "params", ("width",)),
        ):
            declared = titles(owner, section)
            for copy in copies:
                actual = titles(copy, section)
                for name in names:
                    with self.subTest(declaration=f"{owner}/1/piece.toml", copy=f"{copy}/1/piece.toml",
                                      field=f"{section}.{name}.title"):
                        self.assertEqual(actual[name], declared[name])

"""Check the shader sources and their declarations in the piece library."""

import tomllib
import unittest
from pathlib import Path

from tools.docs.example_checks import data

ROOT = Path(__file__).resolve().parents[3]
EXAMPLES = "src/compute/programs/library/pieces/*/*/*.*"


class ShaderExamples(unittest.TestCase):
    def test_piece_files_and_pick_resources(self):
        folders = sorted({path.parent for path in ROOT.glob(EXAMPLES)})
        self.assertTrue(folders)
        for folder in folders:
            with self.subTest(piece=folder.relative_to(ROOT)):
                piece = tomllib.loads((folder / "piece.toml").read_text(encoding="utf-8"))
                files = {path.stem: path.read_text(encoding="utf-8")
                         for path in folder.iterdir() if path.suffix in {".wgsl", ".luau"}}
                for stage in ("derive", "draw", "ui"):
                    if stage in piece:
                        self.assertTrue(files[stage].strip())
                data.check_blueprint({**piece, "files": files}, ROOT)
                pick = piece.get("draw", {}).get("pick")
                if pick:
                    self.assertIn(pick["resource"], {resource["id"] for resource in piece["resources"]})

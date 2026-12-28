"""Check the input files for the programmable graphics acceptance suite."""

import tomllib
import unittest
from pathlib import Path

from tools.docs.example_checks import data

ROOT = Path(__file__).resolve().parents[3]
EXAMPLES = "tests/acceptance/programmable_graphics/pieces/*/piece.toml"


class PieceExamples(unittest.TestCase):
    def test_piece_sources(self):
        manifests = sorted(ROOT.glob(EXAMPLES))
        self.assertTrue(manifests)
        for path in manifests:
            with self.subTest(piece=path.parent.name):
                piece = tomllib.loads(path.read_text(encoding="utf-8"))
                data.check_blueprint(piece, ROOT)
                self.assertEqual(piece["name"], path.parent.name)
                for stage in ("derive", "draw"):
                    if stage in piece:
                        self.assertTrue(path.with_name(f"{stage}.wgsl").read_text(encoding="utf-8").strip())

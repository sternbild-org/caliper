"""Check the files of each UI piece. The UI suite compiles and runs the modules."""

import tomllib
import unittest
from pathlib import Path

from tools.docs.example_checks import data

ROOT = Path(__file__).resolve().parents[3]
EXAMPLES = "examples/luau/**/*.*"


class UiExamples(unittest.TestCase):
    def test_ui_piece_files(self):
        paths = sorted(ROOT.glob(EXAMPLES))
        self.assertTrue(paths)
        for path in paths:
            with self.subTest(example=path.relative_to(ROOT)):
                if path.name == "piece.toml":
                    manifest = tomllib.loads(path.read_text(encoding="utf-8"))
                    self.assertEqual(path.parent.name, str(manifest["version"]))
                    self.assertEqual(path.parent.parent.name, manifest["name"])
                    self.assertIn("ui", manifest)
                    source = path.with_name("ui.luau")
                else:
                    self.assertEqual(path.suffix, ".luau")
                    if path.name == "ui.luau":
                        self.assertTrue(path.with_name("piece.toml").is_file())
                        continue
                    source = path
                    manifest = {"name": path.stem, "ui": {}}
                body = source.read_text(encoding="utf-8")
                self.assertTrue(body.strip())
                data.check_blueprint({**manifest, "files": {"ui": body}}, ROOT)

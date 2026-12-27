"""Check the files that belong to each example blueprint instrument."""

import tomllib
import unittest
from pathlib import Path

from tools.docs.example_checks import data

ROOT = Path(__file__).resolve().parents[3]
EXAMPLES = "examples/*/instruments/*/*.caliper.toml"


class ManifestExamples(unittest.TestCase):
    def test_manifest_and_blueprint_describe_the_same_instrument(self):
        manifests = sorted(ROOT.glob(EXAMPLES))
        self.assertTrue(manifests)
        for path in manifests:
            with self.subTest(manifest=path.name):
                instrument = tomllib.loads(path.read_text(encoding="utf-8"))["instrument"]
                if instrument.get("kind", "library") == "library":
                    self.assertNotIn("blueprint", instrument)
                    continue
                self.assertEqual(instrument["kind"], "blueprint")
                blueprint = path.with_name(instrument["blueprint"])
                self.assertEqual(blueprint.name, f"{path.parent.name}.blueprint.toml")
                content = tomllib.loads(blueprint.read_text(encoding="utf-8"))
                data.check_blueprint(content, ROOT)
                self.assertEqual(instrument["name"], content["instrument"]["title"])
                if "description" in content["instrument"]:
                    self.assertEqual(instrument["summary"], content["instrument"]["description"])

    def test_table_types_use_the_blueprint_schema(self):
        with self.assertRaisesRegex(ValueError, "layout_locked"):
            data.parse("toml", '[instrument]\nlayout_locked = "yes"', ROOT)

"""Check example instruments against their manifests."""

import re
import tomllib
import unittest
from pathlib import Path

from tools.boundaries.check_app_names_no_instrument import BEGIN_TITLE
from tools.boundaries.native_source import STRING_LITERAL, strip_comments
from tools.docs.example_checks import data

ROOT = Path(__file__).resolve().parents[3]
EXAMPLES = "examples/*/instruments/*/*.caliper.toml"


class ManifestExamples(unittest.TestCase):
    def test_hello_world_text_matches_the_manifest(self):
        # The catalog reads the manifest. The project template ships both files.
        folder = ROOT / "examples/hello_world"
        manifest = folder / "hello_world.caliper.toml"
        instrument = tomllib.loads(manifest.read_text(encoding="utf-8"))["instrument"]
        source = strip_comments((folder / "hello_world.cpp").read_text(encoding="utf-8"))

        macro = re.search(r"^\s*CALIPER_INSTRUMENT\s*\(", source, re.MULTILINE)
        self.assertIsNotNone(macro, f"Missing descriptor for {manifest.name}")
        descriptor = source[macro.end():]
        for field in ("name", "summary", "tag"):
            with self.subTest(declaration=manifest.name, field=field):
                values = re.findall(rf"\.{field}\s*=\s*{STRING_LITERAL.pattern}\s*,", descriptor)
                self.assertEqual(values, [instrument[field]])

        # The dock hint identifies the window by its title.
        dock = rf"\bcaliper::ui::dock_hint\s*\([^,]+,\s*{STRING_LITERAL.pattern}\s*,"
        for use, pattern in (("dock_hint", dock), ("ImGui::Begin", BEGIN_TITLE.pattern + r"\s*[,)]")):
            with self.subTest(declaration=manifest.name, field="name", use=use):
                self.assertEqual(re.findall(pattern, source), [instrument["name"]])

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

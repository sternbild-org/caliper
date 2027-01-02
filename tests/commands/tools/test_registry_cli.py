"""Tests of the Caliper CLI declaration and its generated surfaces."""

import sys
import tomllib
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools/registry"))

import registry_cli

from tools.docs.readers import cli


class CliRegistryTests(unittest.TestCase):
    def setUp(self):
        with (ROOT / registry_cli.CLI_TOML_REL).open("rb") as source:
            self.data = tomllib.load(source)

    def test_invocations(self):
        registry_cli.validate_cli(self.data)

    def test_usage_header(self):
        expected = (ROOT / registry_cli.CLI_HEADER_REL).read_text(encoding="utf-8")
        self.assertEqual(registry_cli.render_cli_header(self.data), expected)

    def test_option_table_follows_the_declared_options_of_one_command(self):
        text = (ROOT / registry_cli.CLI_TOML_REL).read_text(encoding="utf-8")
        declared = '--frames = { value = "<N>"'
        self.assertIn(declared, text)
        with TemporaryDirectory() as folder:
            source = Path(folder) / registry_cli.CLI_TOML_REL
            source.parent.mkdir()
            source.write_text(text.replace(declared, declared.replace("<N>", "<count>")), encoding="utf-8")
            options = [option for option, in cli.read("options shot", Path(folder)).rows]
        self.assertIn("--frames <count>", options)
        self.assertNotIn("--port <n>", options)
        # --api carries the options of its group.
        first = options.index("--api")
        self.assertEqual(options[first + 1:first + 4], ["--api-port <n>", "--api-token-file <file>", "--allow-control"])

    def test_invalid_declarations(self):
        for location, field, value, message in (
            ((), "schema_version", True, "schema_version"),
            (("reference", "demo_actions"), "other", "Extra action.", "descriptions differ"),
            (("reference", "setup"), "--launch", "Extra option.", "descriptions differ"),
            (("options", "--url"), "values", "<link>", "unknown keys"),
            (("options", "--api"), "children", ["--api"], "leaf option"),
            (("entries", "list"), "parts", ["--unknown"], "unknown option"),
            (("entries", "list"), "parts", ["--workspace", "--workspace"], "distinct"),
            (("entries", "shot"), "required", ["--port"], "required"),
            (("entries", "setup_remove"), "required", [], "duplicate invocation"),
            (("entries", "setup"), "parts", ["[<feature>...]"], "duplicate invocation"),
            (("entries", "demo", "actions", "install"), "default", True, "default action"),
            (("entries", "demo", "actions", "list"), "parts", ["--port"], "action options"),
        ):
            with self.subTest(location=location, field=field):
                row = self.data
                for key in location:
                    row = row[key]
                original = row.copy()
                row[field] = value
                with self.assertRaisesRegex(ValueError, message):
                    registry_cli.validate_cli(self.data)
                row.clear()
                row.update(original)


if __name__ == "__main__":
    unittest.main()

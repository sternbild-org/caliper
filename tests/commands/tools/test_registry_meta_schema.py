"""Check schema refusals before a comparison with generated files."""

import json
import shutil
import tempfile
import unittest
from pathlib import Path

from tools.registry import registry

ROOT = Path(__file__).resolve().parents[3]


class CommandSchemaRefusals(unittest.TestCase):
    def check_definition(self, schema, diagnostic):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            shutil.copytree(ROOT / "registry", root / "registry")
            source = root / "registry/commands.toml"
            # An unused definition cannot cause drift in a generated command.
            text = source.read_text(encoding="utf-8")
            entry = f"unused = '{json.dumps(schema)}'"
            source.write_text(text.replace("[defs]", f"[defs]\n{entry}"), encoding="utf-8")
            with self.assertRaisesRegex(ValueError, diagnostic):
                registry.check_registries(root, ["commands"], include_index=False)

    def test_negative_length_fails_the_meta_schema(self):
        self.check_definition({"type": "string", "minLength": -1}, "unused.*minLength")

    def test_project_keyword_is_not_a_reference(self):
        self.check_definition({"$use": "id"}, r"unused.*\$use")

    def test_valid_keyword_outside_the_command_subset(self):
        self.check_definition({"type": "integer", "const": 1}, "unused.*const")

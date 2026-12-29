"""Check the forms that the draft permits but the command layer refuses."""

import json
import unittest
from pathlib import Path

from jsonschema import Draft202012Validator

from tools.registry import registry, registry_commands


class CommandSchemaSubset(unittest.TestCase):
    def test_empty_enum_in_an_unused_definition(self):
        data = registry.load_registry(Path(__file__).resolve().parents[3], "commands")
        data["defs"]["unused"] = '{"type":"string","enum":[]}'
        with self.assertRaisesRegex(registry_commands.TableError, "unused.*enum"):
            registry_commands.check_documents(data)

    def test_published_schemas_match_the_declared_subset(self):
        fixtures = Path(__file__).resolve().parents[1] / "schema_suite/fixtures"
        validator = Draft202012Validator(registry_commands.SUBSET)
        for table in ("inside", "outside"):
            groups = json.loads((fixtures / f"{table}.json").read_bytes())
            for name, group in groups.items():
                with self.subTest(group=name):
                    self.assertEqual(validator.is_valid(group["schema"]), table == "inside")

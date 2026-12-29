"""Check the forms that the draft permits but the command layer refuses."""

import unittest
from pathlib import Path

from tools.registry import registry, registry_commands


class CommandSchemaSubset(unittest.TestCase):
    def test_empty_enum_in_an_unused_definition(self):
        data = registry.load_registry(Path(__file__).resolve().parents[3], "commands")
        data["defs"]["unused"] = '{"type":"string","enum":[]}'
        with self.assertRaisesRegex(registry_commands.TableError, "unused.*enum"):
            registry_commands.check_documents(data)

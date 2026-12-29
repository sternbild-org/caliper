"""Check the decoded input documents and the bounds used by the C++ validator."""

import json
import unittest
from pathlib import Path

from tests.commands.tools.test_registry_command_schemas import check_document
from tools.registry import registry, registry_inputs

ROOT = Path(__file__).resolve().parents[3]


class InputDocuments(unittest.TestCase):
    def setUp(self):
        self.data = registry.load_registry(ROOT, "inputs")

    def test_documents(self):
        for name, (_, document) in registry_inputs.build(self.data, documents=True).items():
            with self.subTest(name=name):
                check_document(document)

    def test_shared_registry_values(self):
        self.data["defs"]["positive_uint32"] = (
            '{"type":"integer","minimum":${versions.abi_epoch},"maximum":${limits.instrument_manifest_max_bytes}}'
        )
        _, schema = registry_inputs.build(self.data)["instrument_manifest"]
        epoch = schema["properties"]["compat"]["properties"]["abi_epoch"]
        self.assertEqual(epoch["minimum"], self.data["_versions"]["entries"]["abi_epoch"]["value"])
        self.assertEqual(epoch["maximum"], self.data["_limits"]["limit"]["instrument_manifest_max_bytes"]["value"])

    def test_invalid_rows(self):
        row = self.data["inputs"][0]
        self.data["inputs"].append(row)
        with self.assertRaisesRegex(ValueError, "duplicate.*instrument_manifest"):
            registry_inputs.validate(self.data)
        self.data["inputs"].pop()
        row["code"] = "instrument.unknown"
        with self.assertRaisesRegex(ValueError, "instrument_manifest.*active"):
            registry_inputs.build(self.data)

    def test_invalid_field_declarations_name_the_reader(self):
        for field in ({"$ref": "#/$defs/missing"}, {"$ref": "#/$defs/positive_uint32"},
                      {"type": "integer", "exclusiveMaximum": 1}):
            with self.subTest(field=field):
                self.data["defs"]["positive_uint32"] = json.dumps(field)
                with self.assertRaisesRegex(ValueError, "instrument_manifest"):
                    registry_inputs.build(self.data)

    def test_integer_bounds_must_leave_the_adjacent_value_distinct(self):
        # Binary64 has 53 significant bits. At 2**53 it rounds the next integer down.
        for key, sign in (("minimum", -1), ("maximum", 1)):
            with self.subTest(key=key):
                field = {"type": "integer", key: sign * (2**53 - 1)}
                self.data["defs"]["unsigned_int32"] = json.dumps(field)
                registry_inputs.build(self.data)
                field[key] += sign
                self.data["defs"]["unsigned_int32"] = json.dumps(field)
                with self.assertRaisesRegex(ValueError, "instrument_manifest.*" + key):
                    registry_inputs.render(self.data)

"""Interpretation tables follow the command and piece declarations in each source tree."""

import unittest

from tools.docs.readers import interpretation


class InterpretationReader(unittest.TestCase):
    def test_expansion_keys_follow_schema_order(self):
        schema = {"shift": {"properties": {"y": {}, "x": {}}, "required": ["x", "y"],
                            "description": "One row per shift."}}
        self.assertEqual(interpretation.expansion_rows(schema),
                         [("shift", "y, x", "One row per shift.")])
        schema["shift"]["required"] = ["x"]
        with self.assertRaisesRegex(ValueError, "shift"):
            interpretation.expansion_rows(schema)

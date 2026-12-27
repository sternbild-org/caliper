"""Interpretation tables follow the command and piece declarations in each source tree."""

import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.readers import interpretation


class InterpretationReader(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def write(self, source, text):
        path = self.root / source
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def test_expansion_keys_follow_schema_order_and_match_the_protocol_set(self):
        self.write(interpretation.PROTOCOL, 'EVAL_EXPANSIONS = {"shift": frozenset(("x", "y"))}')
        schema = {"shift": {"properties": {"y": {}, "x": {}}, "required": ["x", "y"],
                            "description": "One row per shift."}}
        self.assertEqual(interpretation.expansion_rows(self.root, schema),
                         [("shift", "y, x", "One row per shift.")])
        self.write(interpretation.PROTOCOL, 'EVAL_EXPANSIONS = {"shift": frozenset(("x",))}')
        with self.assertRaisesRegex(ValueError, "shift"):
            interpretation.expansion_rows(self.root, schema)

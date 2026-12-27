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

    def test_only_declared_graph_inputs_select_trace_tensors(self):
        self.write(interpretation.GRAPH, """
[[inputs]]
name = "graph_counts"
dtype = "i32"
[[inputs]]
name = "weights"
dtype = "f32"
""")
        self.write(interpretation.PIECES, 'dtype_names = {"int32": "i32", "float32": "f32"}')
        self.write(interpretation.PUBLISH, """
INTERPRETATION_TENSORS = frozenset({"trace.weights", "trace.probs", "trace.counts"})
""")
        table = interpretation.read("trace-sources", self.root)
        self.assertEqual(table.rows, [("live:trace.counts", "int32"), ("live:trace.weights", "float32")])
        self.write(interpretation.PUBLISH, 'INTERPRETATION_TENSORS = frozenset({"trace.counts"})')
        with self.assertRaisesRegex(ValueError, "trace.weights"):
            interpretation.read("trace-sources", self.root)

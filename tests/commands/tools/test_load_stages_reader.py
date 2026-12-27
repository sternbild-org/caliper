"""Load stage names follow the benchmark declarations without a benchmark run."""

import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.readers import load_stages


class LoadStagesReader(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.source = self.root / "tools/bench/bench_load.py"
        self.source.parent.mkdir(parents=True)

    def test_view_stages_expand_in_declaration_order(self):
        self.source.write_text("""
raise RuntimeError("The reader must not import the benchmark")
VIEW = ("view.wait", "view.done")
STAGES = ("start", *VIEW, "end")
""")
        table = load_stages.read("intervals", self.root)
        self.assertEqual(table.rows, [("start",), ("view.wait",), ("view.done",), ("end",)])

    def test_computed_stages_cannot_disappear_from_the_table(self):
        self.source.write_text('VIEW = get_views()\nSTAGES = ("start", *VIEW)\n')
        with self.assertRaisesRegex(ValueError, "VIEW"):
            load_stages.read("intervals", self.root)

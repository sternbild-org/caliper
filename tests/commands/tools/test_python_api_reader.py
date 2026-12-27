"""The view table follows public call declarations without a package import."""

import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.readers import python_api


class PythonApiReader(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        package = self.root / "sdk/python/caliper"
        package.mkdir(parents=True)
        self.wire = package / "_wire_frame.py"
        (package / "__init__.py").write_text('''
__all__ = ["show", "audio", "watch"]
__all__ += ["lines"]

def lines(data, name="lines", *, rate=None): ...
def audio(name, samples, *, rate=None): ...
def watch(model, *, rate=None): ...
def private(data, name="private", rate=None): ...
def show(data, name="tensor", rate=None):
    """Show the tensor as a heatmap
    or an image.

    Use lines for a curve.
    """
''')

    def test_public_views_follow_export_order_and_share_the_tensor_call(self):
        self.wire.write_text("class Kind:\n    HEATMAP = 1\n    IMAGE = 2\n    LINES = 3\n    AUDIO = 4\n")
        table = python_api.read("view functions", self.root)
        self.assertEqual(table.rows, [("caliper.show()", "Heatmap or Image"), ("caliper.lines()", "Lines")])

    def test_a_view_without_a_declared_kind_fails(self):
        self.wire.write_text("class Kind:\n    HEATMAP = 1\n    IMAGE = 2\n")
        with self.assertRaisesRegex(ValueError, "lines"):
            python_api.read("view functions", self.root)

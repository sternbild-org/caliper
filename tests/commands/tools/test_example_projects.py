"""An example needs a declared test owner. A path in a test body proves nothing."""

import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.bound_examples import collect_test_sources


class ExampleProjects(unittest.TestCase):
    def test_only_the_declared_input_has_an_owner(self):
        root = Path(self.enterContext(TemporaryDirectory()))
        tests = root / "tests/commands"
        tests.mkdir(parents=True)
        owner = tests / "test_host.cpp"
        owner.write_text('void run() { open("examples/other.cpp"); }')
        source = root / "examples/host.cpp"
        source.parent.mkdir()
        source.touch()
        manifest = root / "tools/docs/example_sources.toml"
        manifest.parent.mkdir(parents=True)
        manifest.write_text('"tests/commands/test_host.cpp" = ["examples/host.cpp"]')
        sources = collect_test_sources(root)
        self.assertIn(Path("examples/host.cpp"), sources)
        self.assertNotIn(Path("examples/other.cpp"), sources)
        source.unlink()
        with self.assertRaisesRegex(ValueError, "examples/host.cpp"):
            collect_test_sources(root)
        source.touch()
        owner.unlink()
        with self.assertRaisesRegex(ValueError, "tests/commands/test_host.cpp"):
            collect_test_sources(root)

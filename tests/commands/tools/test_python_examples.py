"""Run each Python example's calculations without its live entry point."""

import doctest
import unittest
from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path

EXAMPLES = "examples/python/**/*.py"


class PythonExamples(unittest.TestCase):
    def test_each_example_checks_its_result(self):
        scripts = sorted(Path(__file__).resolve().parents[3].glob(EXAMPLES))
        self.assertTrue(scripts, f"No Python examples match {EXAMPLES}")
        for script in scripts:
            with self.subTest(script=script.name):
                spec = spec_from_file_location(script.stem, script)
                module = module_from_spec(spec)
                spec.loader.exec_module(module)
                result = doctest.testmod(module)
                self.assertTrue(result.attempted, "The example needs a doctest for its result.")
                self.assertEqual(result.failed, 0)

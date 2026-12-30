"""A retained constant needs a current Vulture report in its own module."""

import tempfile
import unittest
from pathlib import Path

from tools.ci.unused_code import problems


class UnusedCodeTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.source = self.root / "wire.py"
        self.source.write_text('TEXT = "text"\n')
        reasons = self.root / "tools/ci/unused_code.toml"
        reasons.parent.mkdir(parents=True)
        reasons.write_text("""\
[[vulture]]
Name = "TEXT"
File = "wire.py"
Class = "Wire constant"
Reason = "The protocol reserves this frame."
Caller = "No sender yet."
""")

    def test_report_matches_the_constant(self):
        self.assertEqual(list(problems({(self.source, 1, "TEXT")}, self.root)), [])

    def test_local_variable_cannot_replace_the_constant(self):
        self.source.write_text('def send():\n    TEXT = "text"\n')
        self.assertEqual(list(problems({(self.source, 2, "TEXT")}, self.root)),
                         ["wire.py: missing definition TEXT"])

    def test_caller_retires_the_reason(self):
        self.source.write_text('TEXT = "text"\nsend(TEXT)\n')
        self.assertEqual(list(problems(set(), self.root)),
                         ["wire.py: Vulture no longer reports TEXT"])


if __name__ == "__main__":
    unittest.main()

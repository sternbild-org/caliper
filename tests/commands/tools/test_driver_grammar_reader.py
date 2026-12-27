"""The blueprint table follows the step forms and help in the live driver header."""

import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.readers import driver_grammar


class DriverGrammarReader(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.header = self.root / "src/runtime/live/live_ui_driver.h"
        self.header.parent.mkdir(parents=True)

    def test_blueprint_rows_keep_optional_arguments_and_wrapped_help(self):
        self.header.write_text("""\
//   other <id>     a general step
// The hooks (set_blueprint_hooks()) supply
// these steps:
//   move <id> [left|right]
//                  move the panel
//                  to that side
//   show [<id>]    show a panel
// The general steps also apply.
""")
        table = driver_grammar.read("blueprint", self.root)
        self.assertEqual(table.rows, [
            ("move <id> [left|right]", "move the panel to that side"),
            ("show [<id>]", "show a panel"),
        ])

    def test_a_step_without_help_is_an_error(self):
        self.header.write_text("// Hooks (set_blueprint_hooks()):\n//   move <id>\n")
        with self.assertRaisesRegex(ValueError, "move"):
            driver_grammar.read("blueprint", self.root)

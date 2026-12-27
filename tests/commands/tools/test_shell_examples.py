"""Check recipe dispatch and declaration changes without a Caliper process."""

import json
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs import bound_examples, example_checks
from tools.docs.check_doc_references import COMMAND_TABLE_REL
from tools.docs.readers import cli


class ShellExamples(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(TemporaryDirectory()))
        self.header = self.root / cli.HEADER
        self.header.parent.mkdir(parents=True)
        self.header.write_text(r'''const char* usage_text() {
            return "usage: caliper [--quiet]\n"
                   "       caliper show [--path <file>]...\n"
                   "       caliper export --out <file>\n"
                   "       caliper project [open | close <id>]\n"
                   "       caliper <group> <verb> [--async]\n";
        }''')
        table = self.root / COMMAND_TABLE_REL
        table.parent.mkdir(parents=True)
        table.write_text(json.dumps({"commands": [
            {"name": "scene.open", "args": {"properties": {"live": {"type": "boolean"}}}},
            {"name": "scene.close", "args": {"properties": {}}},
        ]}))

    def recipe(self, body, language="sh", checks=None):
        page = f"<!-- recipe -->\n~~~{language}\n{body}\n~~~\n"
        if checks is None:
            checks = example_checks.validators()
        fence, = bound_examples.scan(self.root, [("docs/start.md", page)], checks)
        self.assertEqual(fence.state, "recipe")

    def test_data_validation_cannot_authorize_a_recipe(self):
        with self.assertRaisesRegex(ValueError, "docs/start.md:2: json recipe"):
            self.recipe("{}", "json", {"json": lambda fence, root: True})

    def test_commands_and_options_follow_the_help_declaration(self):
        self.recipe("MODE=demo ./build/caliper show \\\n  --path='a file' | cat")
        self.recipe('echo "$(caliper show --path a --path b)" && "$CALIPER" project open')
        self.header.write_text(self.header.read_text().replace("--path", "--source"))
        for call in ("caliper show --path=x", "caliper obsolete", "caliper show --quiet",
                     "caliper show --source", "caliper --quiet=yes", "caliper export",
                     'echo "$(caliper project delete)"'):
            with self.subTest(call=call), self.assertRaisesRegex(ValueError, "sh recipe"):
                self.recipe(call)

    def test_group_options_belong_to_the_declared_verb(self):
        self.recipe("caliper scene open --no-live --async")
        for call in ("caliper scene erase", "caliper scene close --live", "caliper scene open --other"):
            with self.subTest(call=call), self.assertRaisesRegex(ValueError, "sh recipe"):
                self.recipe(call)

    def test_repository_paths_must_exist_even_in_option_values(self):
        self.recipe(f"cat ./{cli.HEADER}")
        with self.assertRaisesRegex(ValueError, "tools/missing.py"):
            self.recipe("python -m tool --input=./tools/missing.py")

    def test_shell_input_is_parsed_without_execution(self):
        output = self.root / "output"
        self.recipe(f"echo value > '{output}' && caliper show", "bash")
        self.assertFalse(output.exists())
        with self.assertRaisesRegex(ValueError, "bash recipe"):
            self.recipe("if true; then caliper show", "bash")

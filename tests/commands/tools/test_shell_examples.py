"""Check recipe dispatch and registry arguments without a Caliper process."""

import shutil
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs import bound_examples, example_checks


class ShellExamples(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(TemporaryDirectory()))
        # No usage text or generated command table is available in this checkout.
        shutil.copytree(Path(__file__).resolve().parents[3] / "registry", self.root / "registry")

    def recipe(self, body, language="sh", checks=None):
        page = f"<!-- recipe -->\n~~~{language}\n{body}\n~~~\n"
        if checks is None:
            checks = example_checks.validators()
        fence, = bound_examples.scan(self.root, [("docs/start.md", page)], checks)
        self.assertEqual(fence.state, "recipe")
        return fence

    def test_data_validation_cannot_authorize_a_recipe(self):
        with self.assertRaisesRegex(ValueError, "docs/start.md:2: json recipe"):
            self.recipe("{}", "json", {"json": lambda fence, root: True})

    def test_recipe_reports_any_unchecked_call_and_checks_the_rest(self):
        self.assertFalse(self.recipe("echo caliper").unchecked_cli)
        self.assertTrue(self.recipe('MODE=demo ./build/caliper show | cat && "$CALIPER" list').unchecked_cli)
        self.assertTrue(self.recipe('echo "$(caliper show)" && caliper instrument list').unchecked_cli)
        with self.assertRaisesRegex(ValueError, "instrument erase"):
            self.recipe("caliper show && caliper instrument erase")

    def test_group_options_belong_to_the_declared_verb(self):
        self.assertFalse(self.recipe("caliper instrument list --no-include_occupied").unchecked_cli)
        self.recipe("caliper instrument open --id sample")
        for call in ("caliper instrument erase", "caliper instrument open --include_occupied",
                     "caliper instrument list --other", "caliper instrument open --id",
                     "caliper instrument list --include_occupied=yes"):
            with self.subTest(call=call), self.assertRaisesRegex(ValueError, "sh recipe"):
                self.recipe(call)

    def test_repository_paths_must_exist_even_in_option_values(self):
        self.recipe("cat ./registry/commands.toml")
        with self.assertRaisesRegex(ValueError, "tools/missing.py"):
            self.recipe("caliper show --input=./tools/missing.py")

    def test_shell_input_is_parsed_without_execution(self):
        output = self.root / "output"
        self.recipe(f"echo value > '{output}' && caliper show", "bash")
        self.assertFalse(output.exists())
        with self.assertRaisesRegex(ValueError, "bash recipe"):
            self.recipe("if true; then caliper show", "bash")

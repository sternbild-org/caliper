"""Check recipe dispatch and registry arguments without a Caliper process."""

import shutil
import tomllib
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs import bound_examples, example_checks
from tools.registry import registry_cli


class ShellExamples(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(TemporaryDirectory()))
        # No usage text or generated command table is available in this checkout.
        shutil.copytree(Path(__file__).resolve().parents[3] / "registry", self.root / "registry")

    def recipe(self, body, language="sh", checks=None):
        page = f"<!-- recipe -->\n~~~{language}\n{body}\n~~~\n"
        if checks is None:
            checks = self.enterContext(example_checks.validators())
        fence, = bound_examples.scan(self.root, [("docs/start.md", page)], checks)
        self.assertEqual(fence.state, "recipe")
        return fence

    def test_data_validation_cannot_authorize_a_recipe(self):
        with self.assertRaisesRegex(ValueError, "docs/start.md:2: json recipe"):
            self.recipe("{}", "json", {"json": lambda fence, root: True})

    def test_recipe_reports_any_unchecked_call_and_checks_the_rest(self):
        self.assertTrue(self.recipe('MODE=demo ./build/caliper "$cmd" | cat && "$CALIPER" list').unchecked_cli)
        self.assertTrue(self.recipe('echo "$(caliper $cmd)" && caliper instrument list').unchecked_cli)
        with self.assertRaisesRegex(ValueError, "instrument erase"):
            self.recipe('caliper "$cmd" && caliper instrument erase')

    def test_top_level_calls_use_the_invocation_and_its_options(self):
        for call in ("caliper", "caliper -h", "caliper shot --help", "caliper --api --api-port=0",
                     "caliper setup --remove examples", "caliper setup torch interp", "caliper setup --list --json",
                     "caliper --instruments a list --instruments=b",
                     "caliper demo install sample --no-models", 'echo "$(caliper setup --python)"',
                     'MODE=test "$CALIPER" shot --launch sample --out page.png'):
            with self.subTest(call=call):
                self.assertFalse(self.recipe(call).unchecked_cli)

    def test_unknown_command_fails_in_a_substitution(self):
        with self.assertRaisesRegex(ValueError, "unknown Caliper CLI command show"):
            self.recipe('echo "$(caliper show)"')

    def test_top_level_options_belong_to_the_command_and_action(self):
        for call in ("caliper --other", "caliper list --port 1", "caliper demo remove sample --no-models",
                     "caliper setup --remove examples --list", "caliper setup --json torch",
                     "caliper setup --python --list", "caliper setup --python torch",
                     "caliper --api-port 0", "caliper --hidden=yes",
                     "caliper dev folder --workspace", "caliper shot --launch sample", "caliper demo erase"):
            with self.subTest(call=call), self.assertRaisesRegex(ValueError, "docs/start.md:2: sh recipe"):
                self.recipe(call)

    def test_option_values_use_the_declared_range_and_set(self):
        # Use a new invocation to check that the options and bounds come from this checkout.
        source = self.root / registry_cli.CLI_TOML_REL
        with source.open("a") as file:
            file.write("""
[options.--count]
value = "<n>"
minimum = 2
maximum = 4
[options.--format]
value = "<format>"
enum = ["csv", "json"]
[entries.export]
verb = "export"
parts = ["--count", "--format"]
""")
        registry_cli.validate_cli(tomllib.loads(source.read_text()))
        self.assertFalse(self.recipe("caliper export --count 2 --format=csv").unchecked_cli)
        self.assertFalse(self.recipe("caliper export --count=4 --format json").unchecked_cli)
        for option in ("--count=1", "--count 5", "--count many", "--format text"):
            with self.subTest(option=option), self.assertRaisesRegex(ValueError, r"--(count|format)"):
                self.recipe("caliper export " + option)

    def test_other_programs_do_not_use_caliper_options(self):
        self.assertFalse(self.recipe("echo caliper show && caliper-viewer --other").unchecked_cli)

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
        self.recipe(f"echo value > '{output}' && caliper info", "bash")
        self.assertFalse(output.exists())
        with self.assertRaisesRegex(ValueError, "bash recipe"):
            self.recipe("if true; then caliper show", "bash")

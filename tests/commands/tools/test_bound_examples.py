"""Check the example states, their owners and the count against a real Git base."""

import io
import subprocess
import sys
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
from unittest.mock import patch

from tools.docs import bound_examples, example_checks

PLAIN = "```python\ncall()\n```\n"
RECIPE = "<!-- recipe -->\n~~~sh\ncaliper list\n~~~\n"
FRAGMENT = "<!-- fragment: A host supplies call(). -->\n"
OUTPUT = "<!-- output: The list command. -->\n"


class BoundExamples(unittest.TestCase):
    def setUp(self):
        self.modules = self.enterContext(patch.object(example_checks, "iter_modules", return_value=[]))
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()
        self.page = self.write("docs/sample.md", PLAIN)
        self.write(".github/workflows/docs.yml", "jobs: {scope: {with: {filter: 'tests/** examples/**'}}}")
        self.write(".github/workflows/pages.yml", "on: {push: {paths: ['tests/**', 'examples/**']}}")
        subprocess.run(["git", "init", "-q"], cwd=self.root, check=True)
        subprocess.run(["git", "add", "docs"], cwd=self.root, check=True)
        subprocess.run(
            ["git", "-c", "user.name=Fixture", "-c", "user.email=fixture.invalid", "commit", "-qm", "Base"],
            cwd=self.root, check=True,
        )

    def write(self, name, text):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
        return path

    def check(self, text, status=0):
        self.page.write_text(text)
        output = io.StringIO()
        with redirect_stdout(output), redirect_stderr(output):
            code = bound_examples.main(["--check", "--root", str(self.root), "--base", "HEAD"])
        self.assertEqual(code, status, output.getvalue())
        return output.getvalue()

    def test_counts_include_unlabeled_output_and_literal_table_markers(self):
        template = "```markdown\n<!-- BEGIN checked demo data -->\n<!-- END checked demo data -->\n```\n"
        text = FRAGMENT + template + OUTPUT + "~~~\nvalue\n~~~\n" + RECIPE + PLAIN
        report = self.check(text)
        for language, state in (("markdown", "fragment"), ("none", "output"), ("sh", "recipe"),
                                ("python", "no marker")):
            self.assertRegex(report, rf"{language}: .*{state}: 1")

    def test_a_marker_belongs_directly_above_one_fence(self):
        for text in (OUTPUT, FRAGMENT + "\n" + PLAIN, OUTPUT + FRAGMENT + PLAIN,
                     "```text\n" + FRAGMENT + "```\n", "<!-- BEGIN recipe steps -->\n" + PLAIN +
                     "<!-- END recipe steps -->\n"):
            with self.subTest(text=text):
                self.assertIn("docs/sample.md:", self.check(text, 1))

    def test_nested_fences_keep_their_marker_and_page_line(self):
        listing = "    ```sh\n    caliper list\n    ```\n"
        report = self.check("1. Commands\n\n    <!-- recipe -->\n" + listing)
        self.assertRegex(report, r"sh: .*recipe: 1")
        self.assertIn("docs/sample.md:5: sh no marker", self.check(PLAIN + "\n" + listing, 1))

    def test_reasons_belong_only_to_fragments_and_output(self):
        for marker in ("<!-- fragment -->", "<!-- output -->", "<!-- output:   -->",
                       "<!-- recipe: list -->", "<!-- fragment: need context ->"):
            with self.subTest(marker=marker):
                self.check(marker + "\n" + PLAIN, 1)

    def test_selections_of_one_test_count_as_one_source(self):
        self.write("tests/test_model.py", "# --8<-- [start:a]\nx = 1\n# --8<-- [end:a]\n"
                                          "# --8<-- [start:b]\ny = 2\n# --8<-- [end:b]\n")
        first = '--8<-- "tests/test_model.py:a"\n'
        second = '--8<-- "tests/test_model.py:b"\n'
        fence = '```python title="Model"\n' + first + second + "```\n"
        self.assertIn("python: included: 1", self.check(fence))
        for text in (FRAGMENT + fence, OUTPUT + fence, "<!-- recipe -->\n" + fence,
                     fence.replace(first, "call()\n"), fence.replace(first, '--8<-- "tests/test_other.py"\n')):
            with self.subTest(text=text):
                self.check(text, 1)

    def test_line_ranges_can_select_the_wrong_code_after_an_edit(self):
        self.write("tests/test_model.py", "x = 1\ny = 2\n")
        for selection in ("1:1", ":2", "1:", "1:1,2:2"):
            with self.subTest(selection=selection):
                report = self.check(f'```python\n--8<-- "tests/test_model.py:{selection}"\n```\n', 1)
                self.assertIn("docs/sample.md:1: python", report)
                self.assertIn("named section", report)

    def test_an_include_needs_a_file_with_a_test_owner(self):
        for name in ("examples/python/sample.py", "src/unrelated.py", "tests/missing.py", "../outside.py"):
            if name.startswith(("examples/", "src/")):
                self.write(name, "value = 1\n")
            with self.subTest(name=name):
                report = self.check(f'```python\n--8<-- "{name}"\n```\n', 1)
                self.assertIn("docs/sample.md:1: python included", report)
                self.assertIn(name, report)
        self.write("tests/commands/tools/test_python_examples.py", 'EXAMPLES = "examples/python/**/*.py"\n')
        self.check('```python\n--8<-- "examples/python/sample.py"\n```\n')

    def test_both_workflows_must_select_each_include(self):
        self.write("tests/support/test_model.py", "x = 1\n")
        fence = '```python\n--8<-- "tests/support/test_model.py"\n```\n'
        self.check(fence)
        for name in ("docs.yml", "pages.yml"):
            with self.subTest(workflow=name):
                path = self.root / ".github/workflows" / name
                original = path.read_text()
                path.write_text(original.replace("tests/**", "tests/*"))
                report = self.check(fence, 1)
                self.assertIn("docs/sample.md:1", report)
                self.assertIn("tests/support/test_model.py", report)
                self.assertIn(name, report)
                path.write_text(original)

    def test_a_move_is_free_but_growth_names_the_new_fence(self):
        self.page.rename(self.root / "docs/moved.md")
        self.check("")
        report = self.check("\n```python\nnew_call()\n```\n", 1)
        self.assertIn("docs/sample.md:2: python no marker", report)
        self.assertRegex(report, r"no marker: 1 at \w+, 2 in docs/")

    def test_marked_data_keeps_its_state_after_validation(self):
        calls = []

        def validate(fence, root):
            self.assertEqual(root, self.root)
            calls.append((fence.line, fence.body, fence.state))
            if fence.body == "bad":
                raise ValueError("invalid data")
            return True

        data = "~~~json\n{}\n~~~\n"
        name = "tools.docs.example_checks.sample"
        self.modules.return_value = [SimpleNamespace(name=name)]
        module = SimpleNamespace(LANGUAGES={"json", "sh"}, validate=validate)
        with patch.dict(sys.modules, {name: module}):
            report = self.check(RECIPE + data + OUTPUT + data + FRAGMENT + data)
            self.assertRegex(report, r"json: .*checked: 1")
            self.assertRegex(report, r"sh: .*recipe: 1")
            self.assertRegex(report, r"json: .*fragment: 1, output: 1")
            self.assertEqual(calls, [
                (2, "caliper list", "recipe"), (5, "{}", "no marker"),
                (9, "{}", "output"), (13, "{}", "fragment"),
            ])
            self.assertIn("docs/sample.md:1: json", self.check(data.replace("{}", "bad"), 1))

    def test_mermaid_syntax_error_names_the_opening_fence(self):
        self.modules.return_value = [SimpleNamespace(name="tools.docs.example_checks.mermaid")]
        diagram = "~~~mermaid\nflowchart LR\n    A --> B\n~~~\n"
        report = self.check(diagram + FRAGMENT + diagram)
        self.assertRegex(report, r"mermaid: .*checked: 1, .*fragment: 1")
        broken = diagram.replace("B", "B[")
        report = self.check(diagram + FRAGMENT + broken, 1)
        self.assertIn("docs/sample.md:6: mermaid fragment", report)

    def test_mermaid_parses_the_selected_lines_of_an_include(self):
        self.modules.return_value = [SimpleNamespace(name="tools.docs.example_checks.mermaid")]
        source = '"""\n# --8<-- [start:chart]\nflowchart LR\nA --> B\n# --8<-- [end:chart]\n"""\n'
        page = '~~~mermaid\n--8<-- "tests/test_sample.py:chart"\n~~~\n'
        path = self.write("tests/test_sample.py", source)
        self.assertIn("mermaid: included: 1", self.check(page))
        path.write_text(source.replace("B", "B["))
        self.assertIn("docs/sample.md:1: mermaid included", self.check(page, 1))

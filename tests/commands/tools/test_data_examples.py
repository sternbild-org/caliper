"""Check the data examples without importing a client or starting a session."""

import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.bound_examples import fences
from tools.docs.example_checks import Fence, data
from tools.navigation.move_files import MoveError

ROOT = Path(__file__).resolve().parents[3]
EXAMPLES = "examples/documentation/**/*.*"


class DataExamples(unittest.TestCase):
    def test_example_files(self):
        examples = sorted(ROOT.glob(EXAMPLES))
        self.assertTrue(examples)
        for path in examples:
            with self.subTest(example=path.relative_to(ROOT)):
                data.validate_file(path, ROOT)

    def test_mcp_clients_start_the_same_server(self):
        servers = {}
        for path in ROOT.glob(EXAMPLES):
            if path.suffix in {".json", ".toml"}:
                config = data.parse(path.suffix[1:], path.read_text(encoding="utf-8"), ROOT)
                for key in ("mcpServers", "mcp_servers"):
                    if key in config:
                        servers[key] = config[key]["caliper"]
        self.assertEqual(Path(servers["mcpServers"]["command"]).name, "caliper-mcp")
        self.assertEqual(servers["mcpServers"], servers["mcp_servers"])

    def test_invalid_data(self):
        for language, body in (
            ("json", '{"values":[NaN]}'),
            ("json", '{"name": "missing end"'),
            ("toml", "key = 1\nkey = 2"),
            ("js", "const value = ;"),
            ("html", "<section></article>"),
            ("html", '<script type="module">export const broken = </script>'),
        ):
            with self.subTest(language=language, body=body), self.assertRaises(ValueError):
                data.validate(Fence("page.md", 1, language, body, "no marker"), ROOT)
        with TemporaryDirectory() as folder:
            # Spaces in place of the tabs make the rule invalid.
            rules = Path(folder) / "bad.moves.tsv"
            rules.write_text("file src/core/old.h src/core/types/value.h\n", encoding="utf-8")
            with self.assertRaisesRegex(MoveError, "Invalid rule on line 1"):
                data.validate_file(rules, ROOT)

    def test_module_syntax_without_evaluation(self):
        body = "import { view } from './missing.js'; throw new Error(view);"
        self.assertTrue(data.validate(Fence("page.md", 1, "js", body, "no marker"), ROOT))

    def test_command_arguments_use_the_command_schema(self):
        body = '{"check_sizes": "yes"}'
        with self.assertRaisesRegex(ValueError, "blueprint.check.*check_sizes"):
            data.validate(Fence("page.md", 1, "json", body, "no marker"), ROOT)

    def test_marked_records_and_table_excerpts_parse(self):
        count = 0
        for page in (ROOT / "docs").rglob("*.md"):
            for fence in fences(str(page.relative_to(ROOT)), page.read_text(encoding="utf-8")):
                if fence.state in {"output", "fragment"} and fence.language in {"json", "toml"}:
                    count += 1
                    with self.subTest(example=fence.location()):
                        self.assertTrue(data.validate(fence, ROOT))
        self.assertGreater(count, 0)

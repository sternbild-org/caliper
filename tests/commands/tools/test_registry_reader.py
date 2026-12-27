"""Exercise registry projections with declarations in a temporary tree."""

import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.readers import registry


class RegistryTables(unittest.TestCase):
    def setUp(self):
        directory = TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        (self.root / "registry").mkdir()

    def declare(self, name, text):
        (self.root / "registry" / f"{name}.toml").write_text(text, encoding="utf-8")

    def test_codes_follow_active_declarations_in_source_order(self):
        self.declare("codes", """
            [entries."draw.z"]
            source = "draw.h"
            status = "active"
            summary = "Missing input."
            [entries."draw.removed"]
            status = "retired"
            [entries."drawing.other"]
            source = "draw.h"
            status = "active"
            [entries."draw.a"]
            source = "draw.h"
            status = "active"
            summary = "Invalid output."
        """)
        table = registry.read("codes draw draw.h", self.root)
        self.assertEqual(table.rows, [("draw.z", "Missing input."), ("draw.a", "Invalid output.")])
        self.assertEqual(table.code, {"Code"})

    def test_limit_changes_reach_the_next_read(self):
        for value in (17, 31):
            self.declare("limits", f"""
                [limit.sample_count]
                status = "active"
                summary = "Samples per draw."
                value = {value}
            """)
            table = registry.read("limits sample", self.root)
            self.assertEqual(table.rows, [("Samples per draw.", str(value))])

    def test_missing_family_cannot_erase_a_table(self):
        self.declare("env", "[entries]")
        with self.assertRaises(ValueError):
            registry.read("env EXAMPLE", self.root)

    def test_copy_uses_the_declared_rule_and_floor_once_per_limit(self):
        self.declare("limits", """
            [limit.example]
            status = "active"
            summary = "Queue size."
            derive = {rule = "share", ratio = 0.25}
            floor = "32 MiB"
            copies = [{file = "api.h"}, {file = "api.h"}]
        """)
        table = registry.read("copies api.h", self.root)
        self.assertEqual(table.rows, [("Queue size.", "share (ratio=0.25), floor 32 MiB")])

    def test_input_rows_require_the_requested_piece_version(self):
        manifest = self.root / "src/compute/programs/library/pieces/sample/2/piece.toml"
        manifest.parent.mkdir(parents=True)
        manifest.write_text("""
            name = "sample"
            version = 1
            inputs = []
        """, encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "expected sample@2"):
            registry.read("inputs sample@2", self.root)

    def test_resources_distinguish_prefixes_and_complete_uris(self):
        header = self.root / "src/agent/mcp/resources.h"
        header.parent.mkdir(parents=True)
        header.write_text("""
constexpr const char* kExampleUriPrefix = "example://folder/";
constexpr const char* kOther = "unrelated";
constexpr const char* kDocumentUri = "example://schema/file";
""", encoding="utf-8")
        self.assertEqual(registry.read("resources", self.root).rows,
                         [("example://folder/",), ("example://schema/file",)])

    def test_agent_commands_keep_the_arguments_and_ignore_help_text(self):
        source = self.root / "src/agent/acp/agents.cpp"
        source.parent.mkdir(parents=True)
        source.write_text("""
static const std::vector<AgentPreset> presets = {
    {"sample", "Example", {"client", "{arg}"}, "Run the command."},
};
""", encoding="utf-8")
        self.assertEqual(registry.read("agents", self.root).rows, [("Example", "client {arg}")])

    def test_mcp_options_come_from_the_declared_synopsis(self):
        source = self.root / "src/agent/mcp/main.cpp"
        source.parent.mkdir(parents=True)
        source.write_text(r'''
static const std::string text = "usage: caliper-mcp [--dir <path>] [--mode a|b]\n"
    "More help with --dir.\n";
''', encoding="utf-8")
        self.assertEqual(registry.read("mcp-options", self.root).rows, [("--dir", "<path>"), ("--mode", "a or b")])

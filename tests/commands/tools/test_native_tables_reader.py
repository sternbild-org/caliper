"""Native tables follow the order and values of declarations in the supplied tree."""

import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.readers import native_tables


class NativeTablesReader(unittest.TestCase):
    def setUp(self):
        directory = TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)

    def source(self, name, text):
        path = self.root / "src" / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def test_only_a_resource_prefix_gets_a_path(self):
        self.source("agent/mcp/resources.h", """
            constexpr const char* kFirstUri = "local://first";
            constexpr const char* kFolderUriPrefix = "local://folder/";
        """)
        self.assertEqual(native_tables.read("resource uris", self.root).rows,
                         [("local://first",), ("local://folder/<path>",)])

    def test_agent_titles_and_commands_follow_preset_order(self):
        self.source("agent/acp/agents.cpp", """
const std::vector<AgentPreset> presets = {
    {"z", "Last", {"run", "-v", "two words"}, "first hint"},
    {"a", "First", {"other"}, "second hint"},
};
""")
        self.assertEqual(native_tables.read("agent presets", self.root).rows,
                         [("Last", "run -v 'two words'"), ("First", "other")])

    def test_unknown_enumerators_cannot_disappear_from_the_table(self):
        self.source("compute/live/live_source.h", "enum class SessionState { New, NEXT(State) };")
        with self.assertRaisesRegex(ValueError, "SessionState"):
            native_tables.read("session states", self.root)

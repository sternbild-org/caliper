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

    def test_file_values_and_labels_share_the_order_of_the_modes(self):
        self.source("core/commands/permissions.h", "enum class AgentMode { view, edit };")
        self.source("app/builder/agent_settings.cpp", """
            const char* names[] = {"view", "edit"};
            const char* words[] = {"View", "Edit here"};
        """)
        self.assertEqual(native_tables.read("mode labels", self.root).rows,
                         [("view", "View"), ("edit", "Edit here")])
        self.assertEqual(native_tables.read("modes", self.root).rows, [("View",), ("Edit here",)])
        self.source("app/builder/agent_settings.cpp", """
            const char* names[] = {"view", "edit"};
            const char* words[] = {"View"};
        """)
        with self.assertRaises(ValueError):
            native_tables.read("modes", self.root)

    def test_preset_arguments_keep_word_boundaries_and_ignore_comments(self):
        self.source("agent/acp/agents.cpp", """
            static const std::vector<AgentPreset> presets = {
                // {"old", "Earlier", {"absent"}, ""},
                {"demo", "Demo", {"tool", "two words"}, "Use {login}; then run."},
            };
        """)
        self.assertEqual(native_tables.read("builtin presets", self.root).rows,
                         [("Demo", "tool 'two words'")])

    def test_only_a_resource_prefix_gets_a_path(self):
        self.source("agent/mcp/resources.h", """
            constexpr const char* kFirstUri = "local://first";
            constexpr const char* kFolderUriPrefix = "local://folder/";
        """)
        self.assertEqual(native_tables.read("resource uris", self.root).rows,
                         [("local://first",), ("local://folder/<path>",)])

    def test_unknown_enumerators_cannot_disappear_from_the_table(self):
        self.source("compute/live/live_source.h", "enum class SessionState { New, NEXT(State) };")
        with self.assertRaisesRegex(ValueError, "SessionState"):
            native_tables.read("session states", self.root)

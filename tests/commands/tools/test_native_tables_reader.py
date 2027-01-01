"""Native tables follow the order and values of declarations in the supplied tree."""

import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.readers import native_tables

ROOT = Path(__file__).resolve().parents[3]


class NativeTablesReader(unittest.TestCase):
    def setUp(self):
        directory = TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)

    def source(self, name, text):
        path = self.root / "src" / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def test_store_limits_use_decimal_units(self):
        self.source("core/stores/duckdb_sizing.h", "".join(
            f"inline constexpr DuckDBSizing k{store}DuckDBLimits {{0.035, 750, 3000, 5, 1, 7}};\n"
            for store in ("Data", "Metrics", "Artifacts")))
        self.assertEqual(native_tables.read("store limits", self.root).rows[0],
                         ("metrics", "3.5% of RAM", "750 MB to 3 GB", "cores / 5", "1 to 7"))

    def test_channels_distinguish_an_empty_unit(self):
        self.source("core/platform/system_feed.h", """
inline constexpr Channel state{"state", "State", ""};
inline constexpr Channel fan{"fan", "Speed", "rpm"};
""")
        self.assertEqual(native_tables.read("system channels", self.root).rows,
                         [("state", "State", "none"), ("fan", "Speed", "`rpm`")])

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
        self.source("compute/live/discovery.h", "enum class SessionState { New, NEXT(State) };")
        with self.assertRaisesRegex(ValueError, "SessionState"):
            native_tables.read("session states", self.root)

    def test_context_targets_match_the_builder(self):
        header = native_tables.source(ROOT, "src/app/builder/inline_chat_agent.h")
        target = header.split("struct WidgetTarget {", 1)[1]
        expected = native_tables.members(target, "Kind")
        table = native_tables.read("target kinds", ROOT)
        self.assertCountEqual([kind for kind, in table.rows], expected)

    def test_landing_sections_follow_the_control_ids(self):
        source = native_tables.source(ROOT, "src/app/pages/landing_screen.cpp")
        ids = native_tables.initializer(source, r"constexpr const char\s*\*\s*kSectionIds\[\d*\]")
        table = native_tables.read("sections", ROOT)
        self.assertEqual([name.lower() for name, in table.rows], ids)

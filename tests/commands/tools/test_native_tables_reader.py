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

    def test_unknown_enumerators_cannot_disappear_from_the_table(self):
        self.source("compute/live/live_source.h", "enum class SessionState { New, NEXT(State) };")
        with self.assertRaisesRegex(ValueError, "SessionState"):
            native_tables.read("session states", self.root)

    def test_cursor_range_excludes_the_current_step(self):
        self.source("core/session/history.h", """
            struct CursorState {
                std::int64_t step = 0;
                std::int64_t oldest = 0;
                std::int64_t newest = 0;
                bool live = true;
            };
        """)
        self.assertEqual(native_tables.read("cursor bounds", self.root).rows,
                         [("oldest",), ("newest",)])

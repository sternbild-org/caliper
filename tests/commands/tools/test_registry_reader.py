"""Exercise registry projections with declarations in a temporary tree."""

import unittest
from pathlib import Path, PureWindowsPath
from tempfile import TemporaryDirectory
from unittest.mock import patch

from tools.docs.readers import registry


class RegistryTables(unittest.TestCase):
    def setUp(self):
        directory = TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        (self.root / "registry").mkdir()

    def declare(self, name, text):
        (self.root / "registry" / f"{name}.toml").write_text(text, encoding="utf-8")

    def test_variables_follow_active_declarations_for_the_selected_callers(self):
        self.declare("env", """
            [entries.FIRST]
            status = "active"
            copies = [{file = "a.py"}, {file = "b.py"}]
            [entries.SECOND]
            status = "retired"
            copies = [{file = "a.py"}]
            [entries.THIRD]
            status = "active"
            copies = [{file = "c.py"}]
        """)
        self.assertEqual(registry.read("variables a.py b.py", self.root).rows, [("FIRST",)])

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

    def test_environment_links_use_forward_slashes_with_windows_paths(self):
        self.declare("env", """
            [entries.EXAMPLE_DIR]
            status = "active"
            summary = "See [Folder](#folder)."
        """)
        with patch.object(registry, "Path", PureWindowsPath):
            table = registry.read("env EXAMPLE", self.root)
        self.assertEqual(table.rows, [("EXAMPLE_DIR", "See [Folder](../reference/folders-and-environment.md#folder).")])

    def test_selected_settings_keep_declaration_order_across_families(self):
        self.declare("limits", """
            [limit.view_rows]
            status = "active"
            value = 12
            [limit.view_columns]
            status = "retired"
            [limit.other]
            status = "active"
            value = 99
            [limit.plot_rows]
            status = "active"
            value = 7
        """)
        table = registry.read("settings plot_rows view_*", self.root)
        self.assertEqual(table.rows, [("view_rows", "12"), ("plot_rows", "7")])
        with self.assertRaisesRegex(ValueError, "missing_rows"):
            registry.read("settings missing_rows view_*", self.root)

    def test_budget_includes_the_memory_share_floor_and_override(self):
        self.declare("limits", """
            [limit.sample_queue]
            status = "active"
            summary = "Queue capacity."
            derive = {rule = "ram_share", share = 0.005}
            floor = "32 MiB"
            env = "SAMPLE_BYTES"
        """)
        table = registry.read("budgets sample", self.root)
        self.assertEqual(table.rows, [("Queue capacity.", "0.5 percent of physical RAM, floor 32 MiB (SAMPLE_BYTES)")])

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

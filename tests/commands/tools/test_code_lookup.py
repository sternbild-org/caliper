"""Check checkout selection, LSP events and source locations without a server."""

import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools"))

import code_lookup as lookup


class CodeLookupTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def test_checkout_uses_the_files_worktree(self):
        (self.root / ".git").touch()
        self.assertEqual(lookup.checkout(self.root / "src/core/session/session.cpp"), self.root)

    def test_missing_clangd_names_the_settings_and_merge(self):
        with self.assertRaisesRegex(ValueError, r"\.clangd.*merge main.*Language Server Settings"):
            lookup.build_folder(self.root)

    def test_empty_index_names_the_command_before_startup(self):
        (self.root / ".clangd").write_text("CompileFlags:\n  CompilationDatabase: other\n")
        (self.root / "other/.cache/clangd/index").mkdir(parents=True)
        self.assertEqual(lookup.build_folder(self.root), self.root / "other")
        with self.assertRaisesRegex(ValueError, "tools/code_lookup.py index"), lookup.session(self.root, "cpp", None):
            self.fail("An empty index cannot supply references")

    def test_location_round_trip_counts_characters_and_decodes_the_uri(self):
        source = self.root / "source #1.ts"
        source.write_text("first\n😀 name\n", encoding="utf-8")
        pos = lookup.position(source, 2, 3)
        self.assertEqual(pos, {"line": 1, "character": 3})
        self.assertEqual(list(lookup.locations(self.root, [(source.as_uri(), pos, "name")])), [
            {"path": source.name, "line": 2, "col": 3, "source": "😀 name", "name": "name"}
        ])

    def test_index_completion_needs_the_end_event(self):
        messages = io.BytesIO()
        for value in ({"kind": "report", "message": "5/5"}, {"kind": "end"}):
            data = json.dumps({"method": "$/progress", "params": {
                "token": "backgroundIndexProgress", "value": value
            }}).encode()
            messages.write(b"Content-Length: %d\r\n\r\n" % len(data) + data)
        messages.seek(0)
        server = lookup.Server(SimpleNamespace(stdout=messages))
        server.read()
        self.assertFalse(server.index_complete)
        server.read()
        self.assertTrue(server.index_complete)
        self.assertEqual(server.index_total, 5)

    def test_diagnostics_keep_include_advice_and_skip_other_hints(self):
        source = self.root / "test.cpp"
        source.write_text("int x;\n")
        issue = {"range": {"start": {"line": 0, "character": 4}}, "message": "message"}
        server = lookup.Server(None)
        server.diagnostics[source.as_uri()] = [
            dict(issue, severity=2), dict(issue, severity=4),
            dict(issue, severity=3, code="missing-includes"), dict(issue, severity=4, code="unused-includes"),
        ]
        rows = lookup.diagnose(server, {}, self.root, source)
        self.assertEqual([(r["severity"], r["code"], r["col"]) for r in rows], [
            ("warning", None, 5), ("information", "missing-includes", 5), ("hint", "unused-includes", 5),
        ])

    def test_unused_rejects_a_position_without_a_symbol(self):
        source = self.root / "test.cpp"
        source.write_text("  // blank\n")
        args = SimpleNamespace(command="unused", file=source, line=1, col=1)
        with patch.object(lookup.Server, "request", return_value=[]), self.assertRaisesRegex(ValueError, "No symbol"):
            list(lookup.lookup(lookup.Server(None), {}, args))

    def test_index_stops_after_a_load_only_pass(self):
        with patch.object(lookup, "session") as session:
            session.return_value.__enter__.side_effect = [
                (SimpleNamespace(index_total=total), {}) for total in (8, 3, 1)
            ]
            self.assertEqual(lookup.index(self.root, 4), [8, 3, 1])
            session.assert_called_with(self.root, "cpp", None, 4)

"""Check checkout selection, LSP events and source locations without a server."""

import contextlib
import io
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools" / "navigation"))

import code_lookup as lookup


class CodeLookupTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        # macOS puts its temporary folder behind a symbolic link. The command also resolves the checkout.
        self.root = Path(folder.name).resolve()

    def run_command(self, *arguments):
        output = io.StringIO()
        with patch.object(sys, "argv", ["code_lookup.py", *map(str, arguments)]), contextlib.redirect_stdout(output):
            try:
                lookup.main()
            except SystemExit as end:
                return end.code, output.getvalue()
        return 0, output.getvalue()

    def test_checkout_uses_the_files_worktree(self):
        (self.root / ".git").touch()
        self.assertEqual(lookup.checkout(self.root / "src/core/session/session.cpp"), self.root)

    def test_missing_clangd_names_the_merge(self):
        with self.assertRaisesRegex(ValueError, r"\.clangd.*Merge main"):
            lookup.build_folder(self.root)

    def test_missing_database_names_the_configure_command_before_startup(self):
        (self.root / ".clangd").write_text("CompileFlags:\n  CompilationDatabase: other\n")
        for diagnose in (False, True):
            with self.subTest(diagnose=diagnose), self.assertRaisesRegex(
                ValueError, r"^Missing other/compile_commands\.json\. Run cmake --preset release "
            ), lookup.session(self.root, "cpp", None, diagnose=diagnose):
                self.fail("clangd guesses the flags of a file without a database")
        with self.assertRaisesRegex(ValueError, "cmake --preset release"):
            lookup.index(self.root, 1)

    def test_diagnostics_need_a_source_that_the_configuration_compiles(self):
        (self.root / ".clangd").write_text("CompileFlags:\n  CompilationDatabase: out\n")
        (self.root / "out").mkdir()
        (self.root / "out/compile_commands.json").write_text(
            json.dumps([{"directory": str(self.root / "out"), "file": "../src/mac.mm"}]))
        with patch.object(lookup.subprocess, "Popen", side_effect=RuntimeError("clangd starts")):
            for name, message in [("src/mac.mm", "clangd starts"), ("src/types.h", "clangd starts"),
                                  ("src/linux.cpp", "src/linux.cpp is not in"), ("src/table.inc", "src/table.inc is not in")]:
                with self.subTest(name=name), self.assertRaisesRegex(Exception, message), \
                        lookup.session(self.root, "cpp", self.root / name, diagnose=True):
                    self.fail("clangd guesses the flags of a source without a compile command")

    def test_empty_index_names_the_command_before_startup(self):
        (self.root / ".clangd").write_text("CompileFlags:\n  CompilationDatabase: other\n")
        (self.root / "other/.cache/clangd/index").mkdir(parents=True)
        (self.root / "other/compile_commands.json").write_text("[]")
        self.assertEqual(lookup.build_folder(self.root), self.root / "other")
        with self.assertRaisesRegex(ValueError, "tools/navigation/code_lookup.py index"), lookup.session(self.root, "cpp", None):
            self.fail("An empty index cannot supply references")

    def test_typescript_opens_a_source_of_each_project(self):
        names = ("web/tsconfig.json", "web/src/main.ts", "web/src/page.ts", "js/tsconfig.json", "js/index.ts",
                 "js/tests/tsconfig.json", "js/tests/index.spec.ts", "tests/support.ts")
        for name in names:
            path = self.root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.touch()
        subprocess.run(["git", "init", "-q"], cwd=self.root, check=True)
        subprocess.run(["git", "add", "."], cwd=self.root, check=True)
        self.assertEqual({p.relative_to(self.root).as_posix() for p in lookup.typescript_files(self.root)},
                         {"web/src/main.ts", "js/index.ts", "js/tests/index.spec.ts"})

    def test_missing_typescript_names_the_install_command(self):
        with self.assertRaisesRegex(ValueError, "^Missing node_modules/.bin/tsc. Run npm ci "), \
                lookup.session(self.root, "typescript", None):
            self.fail("The server comes from the root npm workspace")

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

    def test_diagnostics_leave_include_advice_to_its_command_and_skip_hints(self):
        source = self.root / "test.cpp"
        source.write_text("int x;\n")
        span = {"start": {"line": 0, "character": 4}, "end": {"line": 0, "character": 5}}
        issue = {"range": span, "message": "message"}
        server = lookup.Server(None)
        server.diagnostics[source.as_uri()] = [
            dict(issue, severity=2), dict(issue, severity=4),
            dict(issue, severity=3, code="missing-includes"), dict(issue, severity=2, code="unused-includes"),
        ]
        rows = list(lookup.diagnose(server, {}, self.root, source))
        self.assertEqual([(r["severity"], r["code"], r["col"]) for r in rows], [("warning", None, 5)])
        with patch.object(server, "request", return_value=[]):
            rows = list(lookup.diagnose(server, {}, self.root, source, includes=True))
        self.assertEqual([r["code"] for r in rows], ["missing-includes", "unused-includes"])

    def test_a_file_with_an_error_ends_diagnose_with_status_one(self):
        source = self.root / "test.py"
        source.write_text("x: int = ''\n")
        (self.root / ".git").touch()
        issue = {"range": {"start": {"line": 0, "character": 9}}, "message": "message"}
        for severity, status in ((1, 1), (2, 0)):
            server = lookup.Server(None)
            server.diagnostics[source.as_uri()] = [dict(issue, severity=severity)]
            with self.subTest(severity=severity), patch.object(lookup, "session") as session:
                session.return_value.__enter__.return_value = server, {}
                self.assertEqual(self.run_command("diagnose", source)[0], status)

    def test_position_without_a_symbol_is_no_empty_result(self):
        source = self.root / "test.cpp"
        source.write_text("  // blank\n")
        for command, message in [("refs", "No symbol"), ("unused", "No symbol"),
                                 ("callers", "No function"), ("def", "No definition")]:
            args = SimpleNamespace(command=command, file=source, line=1, col=1)
            with self.subTest(command=command), patch.object(lookup.Server, "request", return_value=[]), \
                    self.assertRaisesRegex(ValueError, message):
                list(lookup.lookup(lookup.Server(None), {"callHierarchyProvider": True}, args))

    def test_lines_that_the_server_leaves_out_are_counted_and_block_the_unused_result(self):
        source = self.root / "ring.py"
        source.write_text("self.pending = []\nself.done = []\n")
        (self.root / "test_ring.py").write_text("view.pending[-1]\nview.pendings\n")
        (self.root / "ring.cpp").write_text("ring.pending = 0;\nring.done = 1;\n")
        subprocess.run(["git", "init", "-q"], cwd=self.root, check=True)
        subprocess.run(["git", "add", "."], cwd=self.root, check=True)

        def reply(server, method, params):
            line = params["position"]["line"]
            declaration = {"uri": source.as_uri(), "range": {"start": {"line": line, "character": 5}}}
            return [declaration] if params["context"]["includeDeclaration"] else []

        def unused(line):
            with patch.object(lookup, "session") as session, patch.object(lookup.Server, "request", reply):
                session.return_value.__enter__.return_value = lookup.Server(None), {}
                return self.run_command("unused", source, line, 6)

        status, output = unused(1)
        self.assertEqual(status, 1)
        self.assertIn("1 other line holds the word pending.", output)
        self.assertIn("git grep -nwF -e pending -- '*.py'\n", output)
        self.assertEqual(unused(2), (0, "0 locations in 0 files\n"))

    def test_include_advice_refuses_a_source_that_clangd_does_not_check(self):
        for name in ("view.mm", "net.py"):
            source = self.root / name
            source.touch()
            (self.root / ".git").touch()
            with self.subTest(name=name), patch.object(lookup, "session", side_effect=RuntimeError("clangd starts")), \
                    self.assertRaisesRegex(ValueError, "C and C\\+\\+"):
                self.run_command("fix-includes", source)

    def test_include_advice_reports_the_individual_edit_without_applying_it(self):
        source = self.root / "example.cpp"
        source.write_text("std::string name;\n")
        span = {"start": {"line": 0, "character": 5}, "end": {"line": 0, "character": 11}}
        issue = {"range": span, "message": "missing", "code": "missing-includes"}
        edit = {"range": span, "newText": "#include <string>\n"}
        uri = source.as_uri()
        server = lookup.Server(None)
        server.diagnostics[uri] = [issue]
        actions = [{"title": title, "diagnostics": [issue], "edit": {"changes": {uri: edits}}}
                   for title, edits in [("batch", [edit, edit]), ("#include <string>", [edit])]]
        with patch.object(server, "request", return_value=actions):
            row, = lookup.diagnose(server, {}, self.root, source, includes=True)
        self.assertEqual(row["proposal"], "#include <string>")
        self.assertEqual(source.read_text(), "std::string name;\n")

    def test_rename_uses_original_utf16_positions_and_preserves_line_endings(self):
        source = self.root / "a #1.ts"
        source.write_bytes("// 😀\r\n'😀'; x(x)\r\n".encode())
        edits = [{"range": {"start": {"line": 1, "character": col}, "end": {"line": 1, "character": col + 1}},
                  "newText": "longer"} for col in (6, 8)]
        change = {"textDocument": {"uri": source.as_uri()}, "edits": edits}
        counts = lookup.apply_rename(self.root, "x", {"documentChanges": [change]})
        self.assertEqual(counts, {source.name: 2})
        self.assertEqual(source.read_bytes(), "// 😀\r\n'😀'; longer(longer)\r\n".encode())

    def test_rename_checks_every_file_before_the_first_write(self):
        first = self.root / "first.py"
        second = self.root / "second.py"
        first.write_text("old")
        second.write_text("new")
        edit = {"range": {"start": {"line": 0, "character": 0}, "end": {"line": 0, "character": 3}},
                "newText": "changed"}
        with self.assertRaisesRegex(ValueError, "Expected old"):
            lookup.apply_rename(self.root, "old", {"changes": {p.as_uri(): [edit] for p in (first, second)}})
        self.assertEqual(first.read_text(), "old")

    def test_index_stops_after_a_load_only_pass(self):
        with patch.object(lookup, "session") as session:
            session.return_value.__enter__.side_effect = [
                (SimpleNamespace(index_total=total), {}) for total in (8, 3, 1)
            ]
            self.assertEqual(lookup.index(self.root, 4), [8, 3, 1])
            session.assert_called_with(self.root, "cpp", None, 4)

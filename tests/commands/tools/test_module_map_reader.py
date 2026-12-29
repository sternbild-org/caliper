"""Check the component names and file comments that supply the Module Map."""

import io
import unittest
from contextlib import redirect_stderr
from pathlib import Path
from tempfile import TemporaryDirectory
from xml.etree import ElementTree

import markdown

from tools.docs import bound_tables
from tools.docs.readers import module_map


class ModuleMapReader(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def write(self, name, text):
        file = self.root / name
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text(text, encoding="utf-8")
        return file

    def test_header_supplies_the_contract_for_all_implementations_and_the_test(self):
        self.write("src/core/example/count.h", "// Count the entries in a .csv file.\n// The caller owns the result.\n"
                                              "#pragma once\n// Another comment.\n")
        for file in ("count.cpp", "platform/count_mac.mm", "platform/count_posix.cpp",
                     "platform/count_linux.cpp", "platform/count_web.cpp", "platform/count_win.cpp",
                     "tests/test_count.cpp"):
            self.write("src/core/example/" + file, "// Implementation.\n")
        self.write("src/app/example/count.h", "// Another layer.\n")
        table = module_map.read("src/core/example", self.root)
        self.assertEqual(table.columns, ("Component", "Purpose", "Files", "Contract"))
        self.assertEqual(table.rows, [(
            "count", "Count the entries in a .csv file.",
            "`src/core/example/count.h`, `src/core/example/count.cpp`, `src/core/example/platform/count_linux.cpp`, "
            "`src/core/example/platform/count_mac.mm`, `src/core/example/platform/count_posix.cpp`, "
            "`src/core/example/platform/count_web.cpp`, `src/core/example/platform/count_win.cpp`, "
            "`src/core/example/tests/test_count.cpp`",
            "The caller owns the result.",
        )])

    def test_standalone_files_keep_their_own_names(self):
        self.write("src/cli/driver.cpp", "/* Start the driver.\n * Errors stop the run. */\nint main();")
        self.write("src/cli/driver_draw.h", "#pragma once\n// Draw one view.\n")
        self.write("src/cli/tests/test_exit.cpp", "// Check the exit code.\n")
        self.assertEqual(module_map.read("src/cli", self.root).rows, [
            ("driver", "Start the driver.", "`src/cli/driver.cpp`", "Errors stop the run."),
            ("driver_draw", "Draw one view.", "`src/cli/driver_draw.h`", ""),
            ("test_exit", "Check the exit code.", "`src/cli/tests/test_exit.cpp`", ""),
        ])

    def test_platform_sources_can_share_a_root_without_a_header(self):
        self.write("src/core/platform/time_posix.cpp", "// Convert the time. Use the local zone.")
        self.write("src/core/platform/time_win.cpp", "// Convert the time.")
        self.write("src/core/platform/tests/test_time.cpp", "")
        self.write("src/core/platform/other_linux.cpp", "// Run on Linux.")
        self.assertEqual(module_map.read("src/core/platform", self.root).rows, [
            ("other_linux", "Run on Linux.", "`src/core/platform/other_linux.cpp`", ""),
            ("time", "Convert the time.", "`src/core/platform/time_posix.cpp`, `src/core/platform/time_win.cpp`, "
             "`src/core/platform/tests/test_time.cpp`", "Use the local zone."),
        ])

    def test_standalone_tests_keep_their_platform_files(self):
        self.write("src/core/example/tests/test_preview.cpp", "// Check the preview.")
        self.write("src/core/example/tests/platform/test_preview_posix.cpp", "")
        self.write("src/core/example/tests/platform/test_draw_linux.cpp", "// Check drawing.")
        self.write("src/core/example/tests/platform/test_draw_mac.mm", "")
        self.assertEqual(module_map.read("src/core/example", self.root).rows, [
            ("test_draw", "Check drawing.", "`src/core/example/tests/platform/test_draw_linux.cpp`, "
             "`src/core/example/tests/platform/test_draw_mac.mm`", ""),
            ("test_preview", "Check the preview.", "`src/core/example/tests/test_preview.cpp`, "
             "`src/core/example/tests/platform/test_preview_posix.cpp`", ""),
        ])

    def test_python_uses_the_module_docstring_without_an_import(self):
        self.write("sdk/python/caliper/_sample.py", '# A different sentence.\n"""Read a sample.\n\n'
                                                    'The caller owns it."""\nraise RuntimeError()')
        self.write("sdk/python/tests/test_sample.py", "")
        self.assertEqual(module_map.read("sdk/python/caliper", self.root).rows, [
            ("_sample", "Read a sample.", "`sdk/python/caliper/_sample.py`, `sdk/python/tests/test_sample.py`",
             "The caller owns it."),
        ])

    def test_browser_and_node_tests_share_the_module_name(self):
        self.write("sdk/js/client/view.ts", "// Draw the view.")
        self.write("sdk/js/tests/view.spec.ts", "")
        self.write("sdk/js/tests/view.node.ts", "")
        self.write("sdk/js/tests/other.node.ts", "")
        self.assertEqual(module_map.read("sdk/js/client", self.root).rows, [
            ("view", "Draw the view.",
             "`sdk/js/client/view.ts`, `sdk/js/tests/view.node.ts`, `sdk/js/tests/view.spec.ts`", ""),
        ])

    def test_shared_test_folder_keeps_unmatched_and_ambiguous_tests(self):
        self.write("sdk/js/view.ts", "// Draw the view.")
        self.write("sdk/js/client/view.ts", "// Draw the client view.")
        self.write("sdk/js/client/data.ts", "// Read the data.")
        self.write("sdk/js/tests/data.node.ts", "")
        self.write("sdk/js/tests/view.spec.ts", "// Check both views.")
        self.write("sdk/js/tests/start.node.ts", "// Check startup.")
        self.assertEqual(module_map.read("sdk/js", self.root).sources, [Path("sdk/js/view.ts")])
        self.assertEqual(module_map.read("sdk/js/client", self.root).sources, [
            Path("sdk/js/client/data.ts"), Path("sdk/js/tests/data.node.ts"), Path("sdk/js/client/view.ts"),
        ])
        self.assertEqual(module_map.read("sdk/js/tests", self.root).rows, [
            ("start.node", "Check startup.", "`sdk/js/tests/start.node.ts`", ""),
            ("view.spec", "Check both views.", "`sdk/js/tests/view.spec.ts`", ""),
        ])

    def test_header_without_a_purpose_cannot_borrow_one(self):
        self.write("src/core/example/item.cpp", "// Source sentence.\n")
        for text in ("#include <array>\n// Type comment.\n", "// Fragment\nint i; // Variable.\n"):
            with self.subTest(text=text):
                self.write("src/core/example/item.h", text)
                with self.assertRaisesRegex(ValueError, r"src/core/example/item\.h.*purpose"):
                    module_map.read("src/core/example", self.root)

    def test_the_lines_that_frame_a_comment_stay_out_of_the_table(self):
        self.write("src/core/example/item.h", "/* ==========\n * Read an item.\n * ----------\n * A == B keeps its text.\n"
                                             " * ==========*/\n")
        self.write("src/core/example/part.h", "#pragma once\n// ==========\n// Read a part.\n// ==========\n")
        self.assertEqual(module_map.read("src/core/example", self.root).rows, [
            ("item", "Read an item.", "`src/core/example/item.h`", "A == B keeps its text."),
            ("part", "Read a part.", "`src/core/example/part.h`", ""),
        ])

    def test_a_title_line_is_the_purpose(self):
        self.write("src/core/example/item.h", "/* ==========\n * item.h - the items\n *\n * Read an item.\n * ==========*/\n")
        self.assertEqual(module_map.read("src/core/example", self.root).rows, [
            ("item", "item.h - the items.", "`src/core/example/item.h`", "Read an item."),
        ])

    def test_comment_patterns_keep_their_text_in_the_rendered_table(self):
        self.write("src/core/example/item.h", "// Read `<item>`. Keep [a][b] and __name__ or `a|b`.")
        text = bound_tables.render(module_map.read("src/core/example", self.root))
        table = ElementTree.fromstring(markdown.markdown(text, extensions=["tables"]))
        cells = ["".join(cell.itertext()) for cell in table.findall("./tbody/tr/td")]
        self.assertEqual(cells, ["item", "Read <item>.", "src/core/example/item.h",
                                 "Keep [a][b] and __name__ or a|b."])

    def test_changed_purpose_fails_the_page_check(self):
        page = "docs/development/module-map.md"
        self.write(page, "<!-- BEGIN generated module_map web/src/page -->\n"
                         "<!-- END generated module_map web/src/page -->\n")
        source = self.write("web/src/page/view.ts", "// Draw the page.\n")
        args = ["--root", str(self.root)]
        self.assertEqual(bound_tables.main([*args, "--write"]), 0)
        source.write_text("// Draw the panel.\n", encoding="utf-8")
        report = io.StringIO()
        with redirect_stderr(report):
            self.assertEqual(bound_tables.main([*args, "--check"]), 1)
        self.assertIn(page, report.getvalue())
        self.assertIn("column Purpose", report.getvalue())

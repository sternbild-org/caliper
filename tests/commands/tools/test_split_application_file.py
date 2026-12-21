"""Moves of whole Caliper App definitions."""

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools"))

from split_application_file import move_members, read_list, task_members


class ApplicationSplit(unittest.TestCase):
    def move(self, source):
        blocks = {"open.h": []}
        move_members(source, {"open": "open.h"}, blocks)
        return blocks["open.h"]

    def test_nested_lambda_and_literal_braces_stay_byte_exact(self):
        method = '    void open() {\n        callback([] {\n            log("}");\n        });\n    }'
        self.assertEqual(self.move(method), [method])

    def test_multiline_default_arguments_stay_on_the_declaration(self):
        method = '    bool open(Source source = {"ui"},\n              bool wait = false) { return wait; }'
        declaration, definition = task_members(self.move(method)[0])
        self.assertEqual(declaration, method[:method.index(" { return")] + ";")
        self.assertEqual(definition, "bool CaliperApp::open(Source source,\n                      bool wait) { return wait; }")

    def test_static_member_has_one_qualified_definition(self):
        decl, body = task_members("    static bool open() { return true; }")
        self.assertEqual(decl, "    static bool open();")
        self.assertEqual(body, "bool CaliperApp::open() { return true; }")

    def test_both_overloads_move_to_the_named_file(self):
        methods = ["    void open(int i) {}", "    void open(Link l) {}"]
        self.assertEqual(self.move("\n".join(methods)), methods)

    def test_platform_guard_stays_with_each_destination(self):
        source = "#if FEATURE\n    void open() {}\n    void close() {}\n#endif\n    void end() {}"
        blocks = {"open.h": [], "close.h": []}
        move_members(source, {"open": "open.h", "close": "close.h", "end": "close.h"}, blocks)
        self.assertEqual(blocks["close.h"], ["#if FEATURE", "    void close() {}", "#endif", "    void end() {}"])

    def test_fallback_definition_keeps_its_else_branch(self):
        source = "#if FEATURE\n    void open() { load(); }\n#else\n    void open() {}\n#endif"
        decl, body = task_members("\n".join(self.move(source)))
        self.assertEqual(decl, "#if FEATURE\n    void open();\n#else\n    void open();\n#endif")
        self.assertEqual(body, "#if FEATURE\nvoid CaliperApp::open() { load(); }\n#else\nvoid CaliperApp::open() {}\n#endif")

    def test_public_and_private_sections_share_a_translation_unit(self):
        sections, owners = read_list([
            "File\tSection\tDefinitions\tState",
            "app.cpp\tstartup\tinitialize\t-",
            "app.cpp\twindow\tcreate_window\t-",
        ])
        self.assertEqual(sections[owners["initialize"]], "app.cpp")
        self.assertEqual(sections[owners["create_window"]], "app.cpp")

    def test_list_rejects_two_owners_of_one_method(self):
        with self.assertRaisesRegex(ValueError, "open"):
            read_list(["File\tSection\tDefinitions\tState", "one.cpp\topen\topen\t-", "two.cpp\tclose\topen\t-"])

    def test_unlisted_method_stops_the_move(self):
        with self.assertRaisesRegex(ValueError, "close"):
            self.move("    void close() {}")


if __name__ == "__main__":
    unittest.main()

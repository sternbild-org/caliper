"""Check the marker grammar with states and kinds from a caller."""

import unittest

from tools.docs.markers import Block, blocks, single


class Markers(unittest.TestCase):
    def test_block_keeps_the_source_lines_and_key(self):
        lines = {
            3: "<!-- BEGIN draft sample kinds -->",
            4: "<!-- BEGIN other sample kinds -->",
            9: "<!-- END draft sample kinds -->",
        }
        self.assertEqual(list(blocks(lines, {"draft"})), [Block(3, 9, "draft", "sample kinds")])

    def test_invalid_pairs_report_the_source_line(self):
        begin = "<!-- BEGIN draft sample -->"
        end = "<!-- END draft sample -->"
        cases = [
            (["<!-- BEGIN draft -->"], "line 1: invalid marker '<!-- BEGIN draft -->'"),
            ([begin, "<!-- BEGIN final inner -->"], "line 2: nested or duplicate block inner"),
            ([begin, end, begin], "line 3: nested or duplicate block sample"),
            ([end], f"line 1: unmatched marker {end}"),
            ([begin, "<!-- END final sample -->"], "line 2: unmatched marker <!-- END final sample -->"),
            ([begin, "<!-- END draft other -->"], "line 2: unmatched marker <!-- END draft other -->"),
            ([begin, "body"], "line 1: missing END for sample"),
        ]
        for lines, message in cases:
            with self.subTest(lines=lines):
                with self.assertRaises(ValueError) as error:
                    list(blocks(dict(enumerate(lines, 1)), {"draft", "final"}))
                self.assertEqual(str(error.exception), message)

    def test_single_marker_without_text(self):
        self.assertEqual(single("<!-- note -->", 1, {"note"}), ("note", None))

    def test_two_word_kind_with_text(self):
        line = "<!-- source file: See lines 2:5. -->"
        self.assertEqual(single(line, 1, {"source file"}), ("source file", "See lines 2:5."))

    def test_invalid_single_marker_reports_the_source_line(self):
        for line in ("<!-- note: -->", "<!-- note:   -->", "  <!-- note -->", "<!-- note --> more"):
            with self.subTest(line=line), self.assertRaisesRegex(ValueError, "^line 7: invalid marker"):
                single(line, 7, {"note"})

    def test_unrelated_comments_are_not_markers(self):
        for line in ("<!-- A comment. -->", "<!-- other -->", "See <!-- note -->"):
            with self.subTest(line=line):
                self.assertIsNone(single(line, 1, {"note"}))

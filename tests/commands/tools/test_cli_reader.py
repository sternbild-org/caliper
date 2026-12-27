"""Each case supplies its own help declaration and reads the resulting table."""

import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.readers import cli


class CliReader(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.header = self.root / "src/cli/cli.h"
        self.header.parent.mkdir(parents=True)

    def declare(self, expression):
        self.header.write_text(
            "inline const char* usage_text() {\n    return " + expression + ";\n}\n",
            encoding="utf-8",
        )

    def test_usage_keeps_alternatives_and_joins_wrapped_invocations(self):
        self.declare(r'''
            "usage: caliper [--source <file|->]\n"
            "       caliper sample [one | two [<id>]]\n"
            "                      [--quiet]\n"
#ifdef CALIPER_WITH_BUILDER
            "       caliper <group> <verb>\n"
#endif
            "       --source - reads stdin.\n"''')
        self.assertEqual(cli.read("usage", self.root).rows, [
            ("caliper [--source <file|->]",),
            ("caliper sample [one | two [<id>]] [--quiet]",),
            ("caliper <group> <verb>",),
        ])

    def test_options_follow_the_selected_command_on_each_read(self):
        self.declare(r'''
            "usage: caliper [--other]\n"
            "       caliper sample [--size <W>x<H>]\n"
            "       caliper sample --drop <item>...\n"''')
        self.assertEqual(cli.read("options sample", self.root).rows, [
            ("--size <W>x<H>",), ("--drop",),
        ])
        self.declare(r'"usage: caliper sample [--path <dir>]\n"')
        self.assertEqual(cli.read("options sample", self.root).rows, [("--path <dir>",)])

    def test_viewer_options_come_from_the_standalone_help(self):
        self.declare(r'"usage: caliper viewer [--other]\n"')
        viewer = self.root / "src/runtime/live/viewer_main.mm"
        viewer.parent.mkdir(parents=True)
        viewer.write_text(r'''
            static void usage() {
                std::fprintf(stderr, "%s\nusage: caliper-viewer [--url <link|->] "
                                     "[--size <w>x<h>] [--quiet]\n", title);
            }''', encoding="utf-8")
        table = cli.read("options viewer", self.root)
        self.assertEqual(table.rows, [("--url <link|->",), ("--size <w>x<h>",), ("--quiet",)])
        self.assertEqual(table.sources, ["src/runtime/live/viewer_main.mm"])

    def test_group_stops_before_the_next_independent_option(self):
        self.declare(r'"usage: caliper [--listen [--port <n>] [--quiet]] [--other]\n"')
        self.assertEqual(cli.read("options --listen", self.root).rows, [
            ("--listen",), ("--port <n>",), ("--quiet",),
        ])

    def test_computed_help_cannot_supply_partial_rows(self):
        self.declare(r'"usage: caliper [--list]\n" + more_help()')
        with self.assertRaises(ValueError):
            cli.read("usage", self.root)

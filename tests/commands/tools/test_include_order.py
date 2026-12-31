"""Check the directive blocks and the read-only command with fixed formatter replies."""

import unittest
from pathlib import Path
from subprocess import CompletedProcess
from tempfile import TemporaryDirectory
from unittest.mock import patch

from tools.boundaries.includes import sort


def reply(text):
    return CompletedProcess(["clang-format"], 0, stdout=text)


@patch("tools.boundaries.includes.sort.subprocess.run")
class IncludeOrderTests(unittest.TestCase):
    def test_original_directives_follow_the_header_groups(self, run):
        own = b' # import <core/view.hpp>  // public'
        project = b'#include "app/a.h" /* first\r\n   and second */'
        library = b'#include <imgui.h>'
        system = b'#include <vector>  // keep both'
        run.return_value = reply('#include "core/view.hpp"\n\n#include "app/a.h"\n\n'
                                 '#include <imgui.h>\n\n#include <vector>\n')
        source = b'\r\n'.join([system, library, own, project, system])
        expected = b'\r\n\r\n'.join([own, project, library, system + b'\r\n' + system])
        self.assertEqual(sort.ordered(Path("src/core/view.mm"), source), expected)
        self.assertEqual(run.call_args.kwargs["input"],
                         '#include <vector>\n#include <imgui.h>\n#include "core/view.hpp"\n#include "app/a.h"\n')

    def test_only_directives_in_the_same_branch_move(self, run):
        prefix = b'\nconst auto s = R"x-y(\n#include <z>\n#include <a>\n)x-y";\n\n#if FLAG\n\n'
        middle = b'\n\n#else\n/*\n#include <z>\n#include <a>\n*/\n'
        suffix = b'\n// separate block\n#include <a>\n#endif\n\nint   n;\n\n'
        first = b'#include <b>\n#include <d>\n'
        second = b'#include <c>\n#include <e>\n'
        run.side_effect = [reply(first.decode()), reply(second.decode())]
        source = prefix + b'#include <d>\n#include <b>\n' + middle + b'#include <e>\n#include <c>\n' + suffix
        self.assertEqual(sort.ordered(Path("a.cpp"), source), prefix + first + middle + second + suffix)

    def test_formatter_cannot_omit_a_header(self, run):
        run.return_value = reply('#include <a>\n')
        with self.assertRaises(ValueError):
            sort.ordered(Path("a.h"), b'#include <a>\n#include <b>\n')

    def test_command_reports_only_disordered_files_and_leaves_all_files_intact(self, run):
        ordered = '#include "core/a.h"\n\n#include <map>\n'
        run.return_value = reply(ordered)
        with TemporaryDirectory() as folder:
            good, gap, reverse = [Path(folder, name) for name in ("a.h", "new file.c", "b.cpp")]
            files = {
                good: ordered,
                gap: ordered.replace("\n\n", "\n"),
                reverse: '#include <map>\n#include "core/a.h"\n',
            }
            for path, text in files.items():
                path.write_bytes(text.encode())
            with self.assertRaises(SystemExit) as error:
                sort.main([str(path) for path in files])
            self.assertEqual([line.split(": ")[0] for line in str(error.exception).splitlines()],
                             [str(gap), str(reverse)])
            for path, text in files.items():
                self.assertEqual(path.read_bytes(), text.encode())

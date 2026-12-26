"""Exercise path moves in a disposable Git checkout."""

import os
import sys
import tempfile
import unittest
from contextlib import chdir
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools" / "navigation"))

import move_files as moves


class FileMoveTest(unittest.TestCase):
    def test_two_moves_update_includes_build_docs_and_test_list(self):
        files = {
            "src/core/old.h": "#pragma once\n",
            "src/core/use.cpp": '#include "core/old.h"\n',
            "tests/check.py": "pass\n",
            "list.txt": "tests/check.py\n",
            "src/core/CMakeLists.txt": "add_library(core use.cpp old.h)\ninstall(FILES old.h DESTINATION include)\n",
            "CMakeLists.txt": "add_test(NAME check COMMAND python ${CMAKE_SOURCE_DIR}/tests/check.py)\n",
            "docs/page.md": "[Header](../src/core/old.h#types) and `tests/check.py`.\n",
            "rules.tsv": "file\tsrc/core/old.h\tsrc/core/types/value.h\nprefix\ttests/\tchecks/\n",
        }
        with tempfile.TemporaryDirectory() as folder, chdir(folder), patch.dict(
            os.environ, GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_NOSYSTEM="1"
        ):
            for name, text in files.items():
                Path(name).parent.mkdir(parents=True, exist_ok=True)
                Path(name).write_text(text, encoding="utf-8")
            moves.git("init", "-q")
            moves.git("add", ".")
            moves.git("-c", "user.name=Test", "-c", "user.email=test", "commit", "-qm", "Base")
            with patch.object(sys, "argv", ["move_files.py", "rules.tsv", "--apply"]):
                moves.main()
            self.assertTrue(Path("src/core/types/value.h").is_file())
            self.assertTrue(Path("checks/check.py").is_file())
            self.assertEqual(Path("src/core/use.cpp").read_text(), '#include "core/types/value.h"\n')
            cmake = Path("src/core/CMakeLists.txt").read_text()
            self.assertIn("use.cpp types/value.h", cmake)
            self.assertIn("install(FILES types/value.h DESTINATION include)", cmake)
            self.assertIn("${CMAKE_SOURCE_DIR}/checks/check.py", Path("CMakeLists.txt").read_text())
            self.assertEqual(Path("list.txt").read_text(), "checks/check.py\n")
            self.assertEqual(Path("docs/page.md").read_text(),
                             "[Header](../src/core/types/value.h#types) and `checks/check.py`.\n")
            self.assertEqual(Path("rules.tsv").read_text(), files["rules.tsv"])
            self.assertEqual(moves.git("diff", "--name-only"), b"")

    def test_partial_rules_cannot_overwrite_an_unmatched_file(self):
        with self.assertRaisesRegex(moves.MoveError, "collision"):
            moves.expand({"a": "100644", "b": "100644"}, [moves.Rule(1, "file", "a", "b")])

    def test_typescript_import_keeps_the_emitted_extension(self):
        refs = moves.References({"web/page.ts": "web/page.ts", "web/view.ts": "sdk/js/view.ts"}, [])
        self.assertEqual(refs.rewrite("web/page.ts", "import './view.js'"), "import '../sdk/js/view.js'")

    def test_included_cmake_file_retains_the_callers_source_directory(self):
        refs = moves.References({"cmake/deps.cmake": "cmake/deps.cmake", "src/one.cpp": "src/two.cpp"}, [])
        source = "target_sources(core PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/one.cpp)"
        self.assertEqual(refs.rewrite("cmake/deps.cmake", source), source.replace("one.cpp", "two.cpp"))

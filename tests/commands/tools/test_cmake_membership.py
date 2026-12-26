"""CMake membership follows the includes of target sources in a private tree."""

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools" / "ci"))
from check_cmake_membership import missing


class MembershipTest(unittest.TestCase):
    def test_only_target_sources_own_headers(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            sources = {
                "tests/main.cpp": '#include "core/module.h"',
                "src/core/module.h": '#include "detail.h"',
                "src/core/detail.h": "",
                "src/other/module.h": '#include "unused.h"',
                "src/other/unused.h": '#include "module.h"',
            }
            for name, text in sources.items():
                (root / name).parent.mkdir(exist_ok=True, parents=True)
                (root / name).write_text(text)
            self.assertEqual(missing({Path("tests/main.cpp")}, set(map(Path, sources)), root),
                             [Path("src/other/module.h"), Path("src/other/unused.h")])

    def test_translation_unit_needs_its_own_target(self):
        with tempfile.TemporaryDirectory() as folder:
            main = Path("src/main.cpp")
            (Path(folder) / "src").mkdir()
            (Path(folder) / main).write_text('#include "other.cpp"')
            other = Path("src/other.cpp")
            self.assertEqual(missing({main}, {main, other}, Path(folder)), [other])


if __name__ == "__main__":
    unittest.main()

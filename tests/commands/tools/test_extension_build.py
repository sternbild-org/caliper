"""The wheel and standalone extension targets use the same build settings."""

import tomllib
import unittest
from pathlib import Path

from tools.package import package_linux


ROOT = Path(__file__).resolve().parents[3]


class ExtensionBuild(unittest.TestCase):
    def test_modules_use_the_shared_linkage_and_wheel_folder(self):
        with (ROOT / "pyproject.toml").open("rb") as project:
            source, = tomllib.load(project)["tool"]["scikit-build"]["wheel"]["packages"]
        package = Path(source).name
        self.assertEqual(package_linux.linux_wheel_package()[0], package)
        for owner in ("sdk/python/CMakeLists.txt", "sdk/python/netio/module.cmake",
                      "src/runtime/embed/python.cmake"):
            with self.subTest(owner=owner):
                text = (ROOT / owner).read_text(encoding="utf-8")
                self.assertNotIn("NB_STATIC", text, "See cmake/CaliperNanobind.cmake")
                self.assertNotIn("NB_SHARED", text, "See cmake/CaliperNanobind.cmake")
                self.assertIn("${CALIPER_NANOBIND_LINKAGE}", text)
                if "LIBRARY DESTINATION" in text:
                    self.assertNotIn(f"LIBRARY DESTINATION {package}", text)
                    self.assertNotIn(f'LIBRARY DESTINATION "{package}"', text)
                    self.assertEqual(text.count("LIBRARY DESTINATION"),
                                     text.count('LIBRARY DESTINATION "${CALIPER_PYTHON_PACKAGE}"'))

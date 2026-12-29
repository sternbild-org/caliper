"""Check the help files that the Linux package tool stages for the archive."""

import unittest
from argparse import Namespace
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

from tools.package import package_linux


class LinuxPackageTest(unittest.TestCase):
    def test_staged_help_keeps_source_paths_and_contents(self):
        with TemporaryDirectory() as folder:
            build = Path(folder)
            for name in ("caliper", "caliper-instrument-host", "caliper-mcp", "uv", "caliper.whl"):
                (build / name).touch()
            for name in ("fonts", "icons"):
                (build / "assets" / name).mkdir(parents=True)
            args = Namespace(app=build / "caliper", mcp=build / "caliper-mcp", uv=build / "uv",
                             wheel=build / "caliper.whl", lib_dir=None, instruments_dir=None)
            stage = build / "stage"
            assets = {name: b"stub" for name in package_linux.wasm_views.FILES}
            with (
                patch.object(package_linux, "require_aarch64_elf"),
                patch.object(package_linux, "wheel_web_assets", return_value=assets),
            ):
                package_linux.stage_package(args, stage)

            source = package_linux.REPO_ROOT / "docs"
            help_dir = stage / "share" / "caliper" / "docs"
            self.assertTrue(help_dir.is_dir(), "missing share/caliper/docs")
            for page in source.rglob("*"):
                copy = help_dir / page.relative_to(source)
                if page.is_symlink():
                    self.assertEqual(copy.readlink(), page.readlink())
                elif page.is_file():
                    self.assertEqual(copy.read_bytes(), page.read_bytes(), page.relative_to(source))

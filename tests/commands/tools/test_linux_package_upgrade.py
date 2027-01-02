"""Check upgrades between two archives from the Linux package tool."""

import subprocess
import tempfile
import unittest
from argparse import Namespace
from pathlib import Path
from unittest.mock import patch

from tests.install.test_install_script import MINIMAL_PATH, _create_mock_uv
from tools.package import package_linux


def files(root):
    return {p.relative_to(root) for p in root.rglob("*") if p.is_file() or p.is_symlink()}


class LinuxPackageUpgrade(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.home = Path(work.name)
        self.prefix = self.home / "package prefix"
        self.runtime = self.prefix / "share/caliper"
        # The archive targets aarch64. The fixture runs only the shell installer and mock uv.
        uname = self.home / "uname"
        uname.write_text('#!/bin/sh\nif [ "$1" = -s ]; then echo Linux; else echo aarch64; fi\n')
        uname.chmod(0o755)
        self.env = {
            "HOME": str(self.home), "PATH": f"{self.home}:{MINIMAL_PATH}",
            "TMPDIR": str(self.home), "CALIPER_DATA_DIR": str(self.home / "data"),
            "CALIPER_AGENT_OFFLINE": "1", "CALIPER_TEST_RUN": "1", "CALIPER_TEST_UI_CLOCK": "1",
            "UV_OFFLINE": "1", "UV_PYTHON_DOWNLOADS": "never",
        }
        for name in ("caliper", "caliper-instrument-host", "caliper-mcp"):
            (self.home / name).touch()
        for name in ("fonts", "icons"):
            (self.home / "assets" / name).mkdir(parents=True)
        _create_mock_uv(self.home / "uv")
        self.first = self.stage("1")
        self.second = self.stage("2")

    def stage(self, version):
        wheel = self.home / f"caliper-{version}.whl"
        wheel.touch()
        args = Namespace(app=self.home / "caliper", mcp=self.home / "caliper-mcp",
                         uv=self.home / "uv", wheel=wheel, lib_dir=None, instruments_dir=None)
        release = self.home / version
        assets = {name: b"fixture" for name in package_linux.wasm_views.FILES}
        with (
            patch.object(package_linux, "require_aarch64_elf"),
            patch.object(package_linux, "wheel_web_assets", return_value=assets),
        ):
            package_linux.stage_package(args, release)
        return release

    def install(self, release, *, success=True):
        result = subprocess.run(["sh", release / "install.sh", "--prefix", self.prefix],
                                env=self.env, text=True, capture_output=True, check=False)
        self.assertEqual(result.returncode == 0, success, result.stderr)

    def record(self):
        contents = (self.runtime / ".install-files").read_bytes()
        header, names = contents.split(b"\n", 1)
        self.assertEqual(header, b"Caliper install files v1")
        return names

    def test_upgrade_removes_only_files_missing_from_the_new_release(self):
        obsolete = [Path(name) for name in ("bin/instruments/old.so", "bin/libold.so.1",
                                           "share/caliper/docs/old page.md")]
        for name in obsolete:
            (self.first / name).parent.mkdir(parents=True, exist_ok=True)
            (self.first / name).write_text("old")
        self.install(self.first)
        for name in obsolete:
            with self.subTest(installed=name):
                self.assertTrue((self.prefix / name).is_file())
        user_files = {name.with_name("mine") for name in obsolete}
        for name in user_files:
            (self.prefix / name).parent.mkdir(parents=True, exist_ok=True)
            (self.prefix / name).write_text("keep")

        self.install(self.second)
        for name in user_files:
            self.assertEqual((self.prefix / name).read_text(), "keep")
        package = files(self.second) - {Path("install.sh"), Path("INSTALL.md")}
        generated = {Path("share/caliper/.install-files"), Path("share/caliper/venv/bin/python")}
        self.assertEqual(files(self.prefix), package | generated | user_files)
        self.assertEqual(self.record(), b"".join(name + b"\0" for name in sorted(bytes(p) for p in package)))

    def test_upgrade_keeps_recorded_files_outside_the_prefix(self):
        (self.first / "bin/libold.so").touch()
        self.install(self.first)
        external = self.home / "commands"
        (self.prefix / "bin").rename(external)
        (self.prefix / "bin").symlink_to(external)
        (external / "libold.so").write_text("keep")

        self.install(self.second)
        self.assertEqual((external / "libold.so").read_text(), "keep")
        self.assertIn(b"bin/libold.so", self.record().split(b"\0"))

    def test_interrupted_upgrade_records_both_releases(self):
        (self.first / "bin/instruments/old.so").touch()
        self.install(self.first)
        # A directory at a new file path stops the bin copy after the runtime copy.
        (self.second / "bin/instruments/new.so").touch()
        (self.prefix / "bin/instruments/new.so").mkdir()
        self.install(self.second, success=False)
        self.assertTrue((self.prefix / "bin/instruments/old.so").is_file())
        self.assertTrue((self.runtime / "wheels/caliper-2.whl").is_file())
        names = self.record().split(b"\0")
        self.assertIn(b"bin/instruments/old.so", names)
        self.assertIn(b"share/caliper/wheels/caliper-2.whl", names)

    def test_runtime_repair_uses_the_recorded_wheel_after_upgrade(self):
        self.install(self.first)
        wheels = self.runtime / "wheels"
        other = wheels / "caliper-other.whl"
        other.write_text("keep")
        self.install(self.second)
        self.assertEqual(other.read_text(), "keep")
        log = self.home / "uv.log"
        result = subprocess.run(["sh", self.runtime / "install.sh", "--runtime-only"],
                                env=dict(self.env, UV_MOCK_LOG=str(log)), text=True, capture_output=True,
                                check=False)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(f" {wheels / 'caliper-2.whl'}|", log.read_text())
        self.assertNotIn(other.name, log.read_text())

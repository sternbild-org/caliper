"""Check package ownership and data retention in a disposable Linux prefix."""

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from test_install_script import INSTALL_SCRIPT, MINIMAL_PATH, _create_mock_uv


class LinuxUninstallTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.home = Path(temporary.name)
        self.prefix = self.home / ".local"
        self.runtime = self.prefix / "share/caliper"
        release = self.home / "release"
        runtime = release / "share/caliper"
        self.entry = release / "install.sh"
        for name in ("bin/uv", "examples/mnist/demo.toml", "demos.json",
                     "requirements.lock", "uv.lock", "wheels/caliper-1.whl"):
            self.put(runtime / name)
        _create_mock_uv(runtime / "bin/uv")
        shutil.copy(INSTALL_SCRIPT, runtime / "install.sh")
        self.entry.symlink_to("share/caliper/install.sh")
        for name in ("caliper", "caliper-mcp", "caliper-instrument-host",
                     "assets/fonts/font", "instruments/example.so", "web/view.js", "libdemo.so.1"):
            self.put(release / "bin" / name).chmod(0o755)
        (release / "bin/libdemo.so").symlink_to("libdemo.so.1")
        # The package runs on aarch64. The fixture executes only shell scripts.
        uname = self.home / "uname"
        uname.write_text('#!/bin/sh\nif [ "$1" = -s ]; then echo Linux; else echo aarch64; fi\n')
        uname.chmod(0o755)
        self.env = dict(HOME=str(self.home), PATH=f"{self.home}:{MINIMAL_PATH}",
                        TMPDIR=str(self.home), UV_OFFLINE="1", UV_PYTHON_DOWNLOADS="never")

    def put(self, file):
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text("original")
        return file

    def invoke(self, *args, script=None, success=True):
        result = subprocess.run(["sh", script or self.entry, *args], cwd=self.home,
                                env=self.env, text=True, capture_output=True)
        self.assertEqual(result.returncode == 0, success, result.stderr)
        return result.stdout

    def test_installed_uninstall_keeps_user_files_and_links_after_upgrade(self):
        user = [self.put(self.prefix / "bin/assets/fonts/mine"),
                self.put(self.runtime / "examples/notes"),
                self.put(self.runtime / "workspace/workspace.duckdb")]
        self.invoke("--prefix", ".local")
        user.append(self.put(self.runtime / "venv/notes"))
        self.invoke("--prefix", self.prefix)
        link = self.prefix / "bin/my-link"
        link.symlink_to(user[0])
        self.invoke("--uninstall", script=self.runtime / "install.sh")
        for file in user:
            self.assertEqual(file.read_text(), "original")
        self.assertTrue(link.is_symlink())
        remaining = {p for p in self.prefix.rglob("*") if p.is_file() or p.is_symlink()}
        self.assertEqual(remaining, {*user, link})

    def test_purge_keeps_unrelated_files_in_shared_data_directory(self):
        self.invoke("--prefix", self.prefix)
        database = self.put(self.runtime / "metrics.duckdb")
        project = self.put(self.runtime / "workspace/project.blueprint.toml")
        note = self.put(self.runtime / "notes")
        self.invoke("--prefix", self.prefix, "--uninstall", "--purge")
        self.assertFalse(database.exists() or project.exists())
        self.assertFalse((self.prefix / "bin/caliper").exists())
        self.assertEqual(note.read_text(), "original")

    def test_uninstall_then_purge_uses_xdg_and_keeps_other_prefixes(self):
        prefix = self.home / "package prefix"
        self.env["XDG_DATA_HOME"] = str(self.home / "xdg")
        data = self.put(self.home / "xdg/caliper/settings.json")
        other = self.put(self.runtime / "settings.json")
        self.invoke("--prefix", prefix)
        self.invoke("--uninstall", "--prefix", prefix.name)
        self.assertFalse((prefix / "bin/caliper").exists())
        self.assertEqual(data.read_text(), "original")
        self.invoke("--uninstall", "--purge", "--prefix", prefix)
        self.assertFalse(data.exists())
        self.assertEqual(other.read_text(), "original")

    def test_purge_checks_override_before_removal(self):
        self.invoke("--prefix", self.prefix)
        other = self.put(self.home / "documents/notes")
        for directory in (self.home, other.parent, self.prefix):
            self.env["CALIPER_DATA_DIR"] = str(directory)
            self.invoke("--uninstall", "--purge", "--prefix", self.prefix, success=False)
            self.assertTrue((self.prefix / "bin/caliper").is_file())
        self.assertEqual(other.read_text(), "original")

    def test_unrecorded_prefix(self):
        command = self.put(self.prefix / "bin/caliper")
        self.put(self.runtime / "demos.json")
        self.invoke("--uninstall", "--prefix", self.prefix, success=False)
        self.assertEqual(command.read_text(), "original")

    def test_replaced_directory(self):
        self.invoke("--prefix", self.prefix)
        saved = self.home / "saved"
        (self.prefix / "bin").rename(saved)
        (self.prefix / "bin").symlink_to(saved)
        self.invoke("--uninstall", "--prefix", self.prefix, success=False)
        self.assertTrue((saved / "caliper").is_file())
        self.assertTrue((self.runtime / "install.sh").is_file())


if __name__ == "__main__":
    unittest.main()

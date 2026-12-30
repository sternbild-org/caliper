"""Check package ownership and data retention in a disposable Linux prefix."""

import shlex
import shutil
import stat
import subprocess
import tempfile
import unittest
from pathlib import Path

from test_install_script import INSTALL_SCRIPT, MINIMAL_PATH, _create_mock_uv


def _files(root):
    return {str(p.relative_to(root)) for p in root.rglob("*") if p.is_file() or p.is_symlink()}


class LinuxUninstallTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.home = Path(temporary.name) / "home"
        self.home.mkdir()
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
                        TMPDIR=str(self.home), CALIPER_DATA_DIR=str(self.runtime),
                        UV_OFFLINE="1", UV_PYTHON_DOWNLOADS="never")

    def put(self, file):
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text("original")
        return file

    def invoke(self, *args, script=None, success=True, umask=-1):
        result = subprocess.run(["sh", script or self.entry, *args], cwd=self.home,
                                env=self.env, text=True, capture_output=True, umask=umask)
        self.assertEqual(result.returncode == 0, success, result.stderr)
        return result.stdout if success else result.stderr

    def test_installed_uninstall_keeps_user_files_and_links_after_upgrade(self):
        user = [self.put(self.prefix / "bin/assets/fonts/mine"),
                self.put(self.runtime / "examples/notes"),
                self.put(self.runtime / "workspace/workspace.duckdb")]
        self.invoke("--prefix", ".local")
        self.invoke("--prefix", self.prefix)
        link = self.prefix / "bin/my-link"
        link.symlink_to(user[0])
        self.invoke("--uninstall", script=self.runtime / "install.sh")
        for file in user:
            self.assertEqual(file.read_text(), "original")
        self.assertTrue(link.is_symlink())
        remaining = {p for p in self.prefix.rglob("*") if p.is_file() or p.is_symlink()}
        self.assertEqual(remaining, {*user, link})

    def test_upgrade_removes_only_files_missing_from_the_new_release(self):
        release = self.entry.parent
        obsolete = ("bin/instruments/old.so", "bin/libold.so.1", "share/caliper/docs/old page.md")
        for name in obsolete:
            self.put(release / name)
        self.invoke("--no-modify-path")
        user_files = set()
        for name in obsolete:
            self.assertTrue((self.prefix / name).is_file())
            (release / name).unlink()
            other = self.put((self.prefix / name).with_name("mine"))
            user_files.add(str(other.relative_to(self.prefix)))

        self.invoke("--no-modify-path", umask=0o027)
        package = _files(release) - {"install.sh"}
        generated = {"share/caliper/.install-files", "share/caliper/venv/bin/python"}
        self.assertEqual(_files(self.prefix), package | generated | user_files)
        receipt = self.runtime / ".install-files"
        self.assertEqual(stat.S_IMODE(receipt.stat().st_mode), 0o640)
        record = receipt.read_bytes().split(b"\n", 1)[1]
        private = {"share/caliper/venv/", "share/caliper/python/", "share/caliper/.uv-cache/"}
        self.assertEqual(record, b"".join(name.encode() + b"\0" for name in sorted(package | private)))

    def test_upgrade_keeps_a_recorded_file_outside_the_prefix(self):
        old = self.put(self.entry.parent / "bin/libold.so")
        commands = self.home / "commands"
        commands.mkdir()
        self.prefix.mkdir()
        (self.prefix / "bin").symlink_to(commands)
        self.invoke("--no-modify-path")
        old.unlink()
        external = commands / old.name
        external.write_text("keep")

        self.invoke("--no-modify-path")
        self.assertTrue(external.is_file())
        self.assertEqual(external.read_text(), "keep")
        record = (self.runtime / ".install-files").read_bytes().split(b"\n", 1)[1]
        self.assertIn(b"bin/libold.so", record.split(b"\0"))

    def test_uninstall_keeps_recorded_commands_outside_the_prefix(self):
        self.invoke("--no-modify-path")
        commands = self.home / "commands"
        (self.prefix / "bin").rename(commands)
        (self.prefix / "bin").symlink_to(commands)
        external = commands / "caliper"
        external.write_text("keep")
        other = self.put(self.runtime / "wheels/caliper-other.whl")

        self.invoke("--uninstall", script=self.runtime / "install.sh")
        self.assertTrue(external.is_file())
        self.assertEqual(external.read_text(), "keep")
        self.assertEqual(other.read_text(), "original")
        self.assertFalse((self.runtime / "wheels/caliper-1.whl").exists())

    def test_uninstall_refuses_an_installation_record_outside_the_prefix(self):
        self.invoke("--no-modify-path")
        shared = self.home / "shared"
        (self.prefix / "share").rename(shared)
        (self.prefix / "share").symlink_to(shared)
        record = shared / "caliper/.install-files"
        before = record.read_bytes()

        self.invoke("--uninstall", "--prefix", self.prefix, success=False)
        self.assertEqual(record.read_bytes(), before)
        self.assertTrue((shared / "caliper/venv/bin/python").exists())
        self.assertTrue((self.prefix / "bin/caliper").exists())

    def test_upgrade_replaces_only_the_recorded_wheel(self):
        self.invoke("--no-modify-path")
        other = self.put(self.runtime / "wheels/caliper-other.whl")
        old = self.entry.parent / "share/caliper/wheels/caliper-1.whl"
        old.rename(old.with_name("caliper-2.whl"))

        self.invoke("--no-modify-path")
        self.assertEqual(_files(self.runtime / "wheels"), {"caliper-2.whl", other.name})
        script = self.runtime / "install.sh"
        recorded = self.runtime / "wheels/caliper-2.whl"
        log = self.home / "uv.log"
        self.env["UV_MOCK_LOG"] = str(log)
        self.invoke("--runtime-only", script=script)
        self.assertIn(f" {recorded}|", log.read_text())
        self.assertNotIn(other.name, log.read_text())

        recorded.unlink()
        error = self.invoke("--runtime-only", script=script, success=False)
        self.assertIn(f"expected one Caliper wheel in {other.parent}", error)
        self.assertEqual(other.read_text(), "original")

    def test_uninstall_after_interrupted_upgrade_removes_both_releases(self):
        release = self.entry.parent
        old = self.put(release / "bin/instruments/old.so")
        self.invoke("--no-modify-path")
        old.unlink()
        self.put(release / "share/caliper/docs/new.md")
        # A directory in place of a new file stops the bin copy after the help copy.
        self.put(release / "bin/instruments/new.so")
        (self.prefix / "bin/instruments/new.so").mkdir()
        self.invoke("--no-modify-path", success=False)
        self.assertTrue((self.runtime / "docs/new.md").is_file())
        self.assertTrue((self.prefix / "bin/instruments/old.so").is_file())

        self.invoke("--uninstall", script=self.runtime / "install.sh")
        self.assertEqual(_files(self.prefix), set())

    def test_used_runtime_and_edited_package_files(self):
        self.invoke()
        self.put(self.runtime / "venv/lib/installed-after-setup")
        self.put(self.runtime / "python/lib/__pycache__/module.pyc")
        self.put(self.runtime / ".uv-cache/wheel")
        (self.prefix / "bin/assets/fonts/font").write_text("edited")
        data = self.put(self.runtime / "workspace/import.csv")
        self.invoke("--uninstall", script=self.runtime / "install.sh")
        self.assertEqual([p for p in self.prefix.rglob("*") if p.is_file()], [data])

    def test_upgrade_and_removal_of_a_restored_prefix(self):
        self.invoke("--no-modify-path")
        restored = self.home / "restored"
        shutil.copytree(self.prefix, restored, symlinks=True)
        self.invoke("--prefix", restored, "--no-modify-path")
        self.invoke("--uninstall", script=restored / "share/caliper/install.sh")
        self.assertFalse((restored / "bin/caliper").exists())
        self.assertTrue((self.prefix / "bin/caliper").is_file())

    def test_purge_removes_the_data_folder_with_imports(self):
        self.invoke()
        self.put(self.runtime / "metrics.duckdb")
        self.put(self.runtime / "workspace/import.csv")
        self.invoke("--uninstall", "--purge", script=self.runtime / "install.sh")
        self.assertFalse(self.runtime.exists())
        self.assertFalse((self.prefix / "bin/caliper").exists())

    def test_uninstall_then_purge_uses_xdg_and_keeps_other_prefixes(self):
        prefix = self.home / "package prefix"
        del self.env["CALIPER_DATA_DIR"]
        self.env["XDG_DATA_HOME"] = str(self.home / "xdg")
        data = self.put(self.home / "xdg/caliper/settings.json")
        other = self.put(self.runtime / "settings.json")
        self.invoke("--prefix", prefix.name)
        output = self.invoke("--uninstall", script=prefix / "share/caliper/install.sh")
        self.assertFalse((prefix / "bin/caliper").exists())
        self.assertEqual(data.read_text(), "original")
        message = next(line for line in output.splitlines() if "--purge" in line)
        command = shlex.split(message.partition("run: ")[2])
        self.assertEqual(command, ["sh", "install.sh", "--uninstall", "--purge", "--prefix", str(prefix)])
        subprocess.run(command, cwd=self.entry.parent, env=self.env, check=True)
        self.assertFalse(data.exists())
        self.assertEqual(other.read_text(), "original")

    def test_purge_checks_override_before_removal(self):
        self.invoke("--prefix", self.prefix)
        other = self.put(self.home / "documents/notes")
        data = self.home / "data"
        config = self.home / "config"
        self.env.update(XDG_DATA_HOME=str(data), XDG_CONFIG_HOME=str(config))
        for directory in (self.home, self.home.parent, data, config, other.parent, self.prefix):
            # A Caliper file does not make a shared folder safe to purge.
            if directory != other.parent:
                self.put(directory / "metrics.duckdb")
            self.env["CALIPER_DATA_DIR"] = str(directory)
            self.invoke("--uninstall", "--purge", "--prefix", self.prefix, success=False)
            self.assertTrue((self.prefix / "bin/caliper").is_file())
        self.assertEqual(other.read_text(), "original")

    def test_profile_repair_and_removal(self):
        profile = self.home / ".profile"
        profile.write_text("# keep this line\n")
        self.invoke("--no-modify-path")
        self.assertEqual(profile.read_text(), "# keep this line\n")
        script = self.runtime / "install.sh"
        for _ in range(2):
            self.invoke("--cli-only", script=script)
        self.assertEqual(profile.read_text().count(">>> caliper initialize >>>"), 1)
        self.invoke("--runtime-only", script=script)
        self.invoke("--uninstall", script=script)
        self.assertEqual(profile.read_text(), "# keep this line\n")

    def test_unrecorded_prefix(self):
        command = self.put(self.prefix / "bin/caliper")
        self.put(self.runtime / "demos.json")
        self.invoke("--uninstall", "--prefix", self.prefix, success=False)
        self.assertEqual(command.read_text(), "original")

    def test_linked_home_and_bin_keep_the_shell_path_and_unrelated_command(self):
        alias = self.home.parent / "alias"
        alias.symlink_to(self.home)
        self.env["HOME"] = str(alias)
        other = self.put(self.prefix / "commands/mine")
        (self.prefix / "bin").symlink_to(other.parent)
        self.invoke()
        profile = self.home / ".profile"
        self.assertIn(str(alias / ".local/bin"), profile.read_text())
        self.assertTrue((other.parent / "caliper").is_file())
        self.invoke("--uninstall", script=alias / ".local/share/caliper/install.sh")
        self.assertFalse(profile.exists())
        self.assertFalse((other.parent / "caliper").exists())
        self.assertEqual(other.read_text(), "original")

    def test_failed_login_shell_leaves_manual_path_setup(self):
        self.env["SHELL"] = "/bin/false"
        output = self.invoke()
        self.assertIn(f"add {self.prefix / 'bin'} to PATH", output)
        self.assertEqual(self.invoke("--cli-profile", script=self.runtime / "install.sh"), "")
        self.assertFalse((self.home / ".profile").exists())


if __name__ == "__main__":
    unittest.main()

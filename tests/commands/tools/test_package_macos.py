"""Disk image output and the Mac package manifest."""

import io
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from threading import Event
from unittest.mock import patch

from tests.install import acceptance_packaged_install
from tools.package import package_macos


class DiskImageOutput(unittest.TestCase):
    def test_job_log_shows_progress_before_the_image_command_exits(self):
        progress = "Creating the volume\n"
        logged = Event()

        class JobLog(io.StringIO):
            def flush(self):
                if progress in self.getvalue():
                    logged.set()

        log = JobLog()

        def run_tool(cmd, **kwargs):
            if cmd[1] == "create":
                script = "import sys; print('Creating the volume', flush=True); sys.stdin.read()"
                with subprocess.Popen([sys.executable, "-c", script], stdin=subprocess.PIPE, **kwargs) as tool:
                    try:
                        # A private capture receives the line in place of the job log.
                        # Read it there too, so a regression fails without a timed wait.
                        if tool.stdout is not None:
                            tool.stdout.readline()
                        else:
                            logged.wait()
                        self.assertIn(progress, log.getvalue())
                    finally:
                        tool.stdin.close()
                return subprocess.CompletedProcess(cmd, tool.returncode)
            return subprocess.CompletedProcess(cmd, 0)

        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            with (
                patch.object(package_macos, "_find_tool", return_value="hdiutil"),
                patch.object(subprocess, "run", run_tool),
                redirect_stdout(log),
            ):
                package_macos._create_and_sign_dmg(root / "Caliper.app", root, root)


class PackageManifest(unittest.TestCase):
    def test_archive_package_passes_only_the_check_without_a_disk_image(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "Caliper.app").mkdir()
            (root / "caliper-cpp").mkdir()
            wheel = root / "caliper-test.whl"
            wheel.touch()
            dist = root / "dist"
            package_macos._emit_release_artifacts(root, root, root, wheel, dist, disk_image=False)

            acceptance_packaged_install._validate_dist_dir(dist, disk_image=False)
            with self.assertRaisesRegex(acceptance_packaged_install.AcceptanceError, package_macos.DMG_NAME):
                acceptance_packaged_install._validate_dist_dir(dist, disk_image=True)


class PackagedAppOutput(unittest.TestCase):
    def test_failure_and_file_share_the_timed_output_without_the_private_token(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            log = root / "live-app.log"
            script = (
                "print('[api] Caliper API on private endpoint')\n"
                "print('or open http://127.0.0.1/?token=planted-value')\n"
                "print('[ui] stopped')\n"
            )
            with self.assertRaises(acceptance_packaged_install.AcceptanceError) as failure:
                acceptance_packaged_install._run_ui_script(
                    [sys.executable, "-c", script],
                    env={"CALIPER_FRAME_LOG": str(root / "frames.tsv")},
                    log_path=log,
                    label="Test app",
                )
            output = log.read_text()
            for text in (output, str(failure.exception)):
                self.assertNotIn("planted-value", text)
                self.assertNotIn("private endpoint", text)
            self.assertIn(output.rstrip(), str(failure.exception))
            first, last = output.splitlines()
            self.assertRegex(first, r"^\[\+\d+\.\d{3} ms\] or open .*\?token=\.\.\.$")
            self.assertRegex(last, r"^\[\+\d+\.\d{3} ms\] \[ui\] stopped$")

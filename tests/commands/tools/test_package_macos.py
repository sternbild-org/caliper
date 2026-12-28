"""Progress from the disk image tools must reach the job log before exit."""

import io
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from threading import Event
from unittest.mock import patch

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

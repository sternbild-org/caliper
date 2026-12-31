"""The package command must report an image failure before it exits."""

import io
import os
import plistlib
import shlex
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest.mock import Mock, patch

from tools.package import package_macos


class DiskImageFailure(unittest.TestCase):
    def test_image_failure_keeps_the_tool_status_and_records_open_files(self):
        self.check_failure("hdiutil", "create")

    def test_attribute_failure_records_the_open_image(self):
        self.check_failure("xattr", "-cr")

    def test_signature_failure_records_the_open_image(self):
        self.check_failure("codesign", "--force")

    def test_signature_check_failure_records_the_open_image(self):
        self.check_failure("codesign", "--verify")

    def test_image_verification_failure_records_the_open_image(self):
        self.check_failure("hdiutil", "verify")

    def check_failure(self, failed_tool, failure):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            app = root / "Caliper.app"
            app.mkdir()
            image = root / package_macos.DMG_NAME
            hdiutil = root / "hdiutil"
            hdiutil.write_text("""#!/usr/bin/env python3
import os
import plistlib
import sys
from pathlib import Path

if sys.argv[1:] == ["info", "-plist"]:
    volume = {"mount-point": "/Volumes/Caliper 1", "dev-entry": "/dev/disk9s1"}
    image = {"image-path": "/private/stage.dmg", "system-entities": [volume]}
    plistlib.dump({"images": [image]}, sys.stdout.buffer)
    sys.exit(0)

operation = sys.argv[1]
if operation == os.environ["FAIL_OPERATION"]:
    if "-verbose" in sys.argv:
        print("Unmounting disk" if operation == "create" else "Checking disk image")
    print(operation, "failed - Resource busy", file=sys.stderr)
    sys.exit(23)
if operation == "create":
    Path(sys.argv[-1]).touch()
""")
            lsof = root / "lsof"
            lsof.write_text("""#!/usr/bin/env python3
import sys

for path in sys.argv[1:]:
    if path.startswith("/"):
        print("reader 123", path)
# An inaccessible file must not replace the image tool's exit code.
sys.exit(1)
""")
            for tool in (hdiutil, lsof):
                tool.chmod(0o755)

            # Exercise the command exit path without a native build or signing tools.
            def package_image(*, out_dir, **kwargs):
                return package_macos._create_and_sign_dmg(app, root, out_dir)

            run = subprocess.run
            commands = []

            def run_tool(cmd, **kwargs):
                tool = Path(cmd[0]).name
                if tool in ("xattr", "codesign"):
                    # These commands use absolute system paths, even with a test PATH.
                    kwargs["executable"] = hdiutil
                if tool in ("hdiutil", "xattr", "codesign"):
                    commands.append(cmd)
                return run(cmd, **kwargs)

            log = io.StringIO()
            with (
                patch.dict(
                    os.environ,
                    PATH=str(root) + os.pathsep + os.environ["PATH"],
                    FAIL_OPERATION=failure,
                ),
                patch.object(package_macos, "package_release", package_image),
                patch.object(subprocess, "run", run_tool),
                redirect_stderr(log),
            ):
                status = package_macos.main(["--out-dir", str(root)])

            steps = [
                ("hdiutil", "create"),
                ("xattr", "-cr"),
                ("codesign", "--force"),
                ("codesign", "--verify"),
                ("hdiutil", "verify"),
            ]
            last = steps.index((failed_tool, failure))
            self.assertEqual(status, 23, log.getvalue())
            operations = [(Path(cmd[0]).name, cmd[1]) for cmd in commands]
            self.assertEqual(operations, steps[:last + 1] + [("hdiutil", "info")])
            for cmd in commands[:last + 1]:
                self.assertEqual(cmd[-1], str(image))
            record = (root / "disk-image.log").read_text()
            if failure == "create":
                self.assertIn("Unmounting disk", record)
            if failure == "verify":
                self.assertIn("Checking disk image", record)
            self.assertIn(f"{failure} failed - Resource busy", record)
            self.assertIn(f"{shlex.join(commands[last])} (exit 23)", record)
            self.assertIn("/dev/disk9s1", record)
            self.assertIn("reader 123 /Volumes/Caliper 1", record)
            self.assertIn("reader 123 /private/stage.dmg", record)
            self.assertIn(f"reader 123 {image}", record)
            self.assertIn(record, log.getvalue())


class ImageJobTrace(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name) / "output with spaces"
        self.root.mkdir()
        self.image = self.root / package_macos.DMG_NAME
        self.events = []
        self.root_owned = False
        self.tracer = None
        self.log = io.StringIO()

    def package(self, job="macos-image", failure=None, unavailable=False, bad_probes=False):
        popen = subprocess.Popen

        def start(cmd, **kwargs):
            # Only the stand-in can run. Its first line confirms the signal is blocked.
            self.assertEqual(cmd, ["/usr/bin/sudo", "-n", "/usr/bin/fs_usage", "-w", "-f", "filesys"])
            self.assertEqual(kwargs["stdin"], subprocess.DEVNULL)
            self.assertEqual(kwargs["stderr"], subprocess.DEVNULL)
            self.events.append("start")
            if unavailable:
                raise OSError("unrelated trace error")
            script = """
import signal
import sys

def event(path, name):
    print(f"10:11:12.123456  open  F=3  (R_____)  {path}  0.000004 W {name}.123", flush=True)

signal.pthread_sigmask(signal.SIG_BLOCK, {signal.SIGTERM})
print("ready", flush=True)
print("unrelated stderr", file=sys.stderr)
event(sys.argv[1], "writer")
event("/Volumes/Caliper/Caliper.app/Contents/MacOS/caliper", "reader")
event("/Volumes/Caliper", "directory")
event(sys.argv[1] + ".part", "unrelated")
event("/other" + sys.argv[1], "unrelated")
event("/Volumes/Caliper Backup/file", "unrelated")
event("/other/Volumes/Caliper/file", "unrelated")
event("/Volumes/Caliper 7/file", "unrelated")
print("unrelated", sys.argv[1], flush=True)
signal.sigwait({signal.SIGTERM})
event(sys.argv[1], "last")
"""
            self.tracer = popen([sys.executable, "-c", script, str(self.image)], **kwargs)
            self.assertEqual(self.tracer.stdout.readline().strip(), b"ready")
            if self.root_owned:
                # Stand in for a root child without any change of privileges.
                self.stop = self.tracer.terminate
                self.tracer.terminate = Mock(side_effect=PermissionError)
            return self.tracer

        def command(cmd, **kwargs):
            tool = Path(cmd[0]).name
            if tool == "sudo":
                self.assertEqual(cmd, ["/usr/bin/sudo", "-n", "/bin/kill", "-TERM", str(self.tracer.pid)])
                self.events.append("stop")
                self.stop()
                return subprocess.CompletedProcess(cmd, 0)
            if tool == "cp":
                return subprocess.CompletedProcess(cmd, 0)
            operation = tool if tool == "lsof" else cmd[1]
            self.events.append(operation)
            if self.tracer:
                self.assertIsNone(self.tracer.poll())
            if operation == "info":
                self.assertEqual(tuple(cmd[1:]), ("info", "-plist"))
                if bad_probes:
                    return subprocess.CompletedProcess(cmd, 1, b"unrelated invalid plist", b"unrelated")
                images = [
                    {"image-path": "/unrelated.dmg", "system-entities": [{"mount-point": "/Volumes/Caliper Backup"}]},
                    {"image-path": str(self.image), "system-entities": [{"dev-entry": "/dev/disk9"}]},
                    {"image-path": "/unrelated-stage.dmg", "system-entities": [
                        {"mount-point": "/Volumes/Caliper", "dev-entry": "/dev/disk9s1"}]},
                ]
                return subprocess.CompletedProcess(cmd, 0, plistlib.dumps({"images": images}), b"unrelated")
            if operation == "lsof":
                self.assertIn("-Fpc", cmd)
                self.assertEqual(set(cmd[cmd.index("--") + 1:]), {str(self.image), "/Volumes/Caliper"})
                if bad_probes:
                    raise OSError("unrelated lsof error")
                return subprocess.CompletedProcess(cmd, 1, b"p123\\ncreader\\n", b"unrelated")
            if operation == failure:
                return subprocess.CompletedProcess(cmd, 23)
            return subprocess.CompletedProcess(cmd, 0)

        with (
            patch.dict(os.environ, GITHUB_ACTIONS="true", GITHUB_JOB=job),
            patch.object(package_macos, "_find_tool", return_value="hdiutil"),
            patch.object(subprocess, "Popen", start),
            patch.object(subprocess, "run", command),
            redirect_stdout(self.log),
            redirect_stderr(self.log),
        ):
            package_macos._create_and_sign_dmg(self.root / "Caliper.app", self.root, self.root)

    def test_trace_spans_the_image_commands_and_excludes_other_paths(self):
        self.package()
        self.assertEqual(self.events, ["start", "create", "-cr", "--force", "--verify", "verify"])
        self.assertEqual(self.tracer.returncode, 0)
        for name in ("writer", "directory", "reader", "last"):
            self.assertIn(name + ".123", self.log.getvalue())
        self.assertNotIn("unrelated", self.log.getvalue())
        self.assertFalse((self.root / "disk-image.log").exists())

    def test_stop_targets_only_the_root_child_after_verification(self):
        self.root_owned = True
        self.package()
        self.assertEqual(self.events[-2:], ["verify", "stop"])
        self.assertEqual(self.tracer.returncode, 0)

    def test_failed_command_keeps_its_status_and_only_its_image_evidence(self):
        with self.assertRaises(package_macos.PackageError) as error:
            self.package(failure="create")
        self.assertEqual(error.exception.exit_code, 23)
        self.assertEqual(self.events, ["start", "create", "info", "lsof"])
        self.assertEqual(self.tracer.returncode, 0)
        record = (self.root / "disk-image.log").read_text()
        self.assertIn("device /dev/disk9", record.splitlines())
        self.assertIn("device /dev/disk9s1", record.splitlines())
        self.assertIn("p123", record.splitlines())
        self.assertIn("creader", record.splitlines())
        self.assertNotIn("unrelated", record + self.log.getvalue())

    def test_unavailable_trace_does_not_replace_the_failed_verification(self):
        with self.assertRaises(package_macos.PackageError) as error:
            self.package(failure="verify", unavailable=True)
        self.assertEqual(error.exception.exit_code, 23)
        self.assertEqual(self.events[-3:], ["verify", "info", "lsof"])
        self.assertIn("fs_usage", self.log.getvalue())
        self.assertNotIn("unrelated", self.log.getvalue())

    def test_probe_errors_stay_private_and_preserve_the_signature_failure(self):
        with self.assertRaises(package_macos.PackageError) as error:
            self.package(failure="--force", bad_probes=True)
        self.assertEqual(error.exception.exit_code, 23)
        self.assertEqual(self.events[-3:], ["--force", "info", "lsof"])
        record = (self.root / "disk-image.log").read_text()
        self.assertNotIn("unrelated", record + self.log.getvalue())

    def test_release_builds_the_image_without_a_trace(self):
        self.package(job="macos-arm64")
        self.assertEqual(self.events, ["create", "-cr", "--force", "--verify", "verify"])

"""The package command must report an image failure before it exits."""

import io
import os
import shlex
import subprocess
import tempfile
import unittest
from contextlib import redirect_stderr
from pathlib import Path
from unittest.mock import patch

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

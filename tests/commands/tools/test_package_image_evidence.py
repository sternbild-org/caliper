"""The package command must report an image failure before it exits."""

import io
import os
import tempfile
import unittest
from contextlib import redirect_stderr
from pathlib import Path
from unittest.mock import patch

from tools.package import package_macos


class DiskImageFailure(unittest.TestCase):
    def test_image_failure_keeps_the_tool_status_and_records_open_files(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            app = root / "Caliper.app"
            app.mkdir()
            image = root / package_macos.DMG_NAME
            hdiutil = root / "hdiutil"
            hdiutil.write_text("""#!/usr/bin/env python3
import plistlib
import sys

if sys.argv[1] == "create":
    if "-verbose" in sys.argv:
        print("Unmounting disk")
    print("create failed - Resource busy", file=sys.stderr)
    sys.exit(23)
if sys.argv[1:] == ["info", "-plist"]:
    volume = {"mount-point": "/Volumes/Caliper 1", "dev-entry": "/dev/disk9s1"}
    image = {"image-path": "/private/stage.dmg", "system-entities": [volume]}
    plistlib.dump({"images": [image]}, sys.stdout.buffer)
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

            log = io.StringIO()
            with (
                patch.dict(os.environ, PATH=str(root) + os.pathsep + os.environ["PATH"]),
                patch.object(package_macos, "package_release", package_image),
                redirect_stderr(log),
            ):
                status = package_macos.main(["--out-dir", str(root)])

            self.assertEqual(status, 23, log.getvalue())
            record = (root / "disk-image.log").read_text()
            self.assertIn("Unmounting disk", record)
            self.assertIn("create failed - Resource busy", record)
            self.assertIn("/dev/disk9s1", record)
            self.assertIn("reader 123 /Volumes/Caliper 1", record)
            self.assertIn("reader 123 /private/stage.dmg", record)
            self.assertIn(f"reader 123 {image}", record)
            self.assertIn(record, log.getvalue())

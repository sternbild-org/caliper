"""Launch MNIST in the hidden Linux app and keep it open for the desktop checks."""

import os
import sys
from pathlib import Path

from caliper._env_gen import CALIPER_TEST_BLUEPRINT_UI

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "acceptance"))
from programmable_graphics import linux_desktop

if __name__ == "__main__":
    # The driver waits for the Run press and signals after the last capture.
    os.environ[CALIPER_TEST_BLUEPRINT_UI] = (
        "setup dismiss; press section:demos; press demo:mnist; press demo-launch:mnist; "
        "page blueprint; tab class_separation; item page:run present; press page:run; "
        "touch started; wait-file checked; quit"
    )
    raise SystemExit(linux_desktop.main(unattended=True))

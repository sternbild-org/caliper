"""Package build host and wheel targets."""
import platform
import re

host = f"{platform.system()} {platform.machine()}"
# The package needs codesign and hdiutil, and its wheel has the tag macosx_14_0_arm64.
builds_dmg = host == "Darwin arm64"

# The viewer is the only wheel target installed as an executable instead of a Python extension.
WHEEL_VIEWER = "caliper-viewer"


def linux_wheel_targets(scikit_build: dict) -> list[str]:
    """Select the Linux override even when another host stages the archive or builds the reference."""
    linux, = (rule for rule in scikit_build["overrides"]
              if re.fullmatch(rule["if"].get("platform-system", ""), "linux"))
    return linux["build"]["targets"]

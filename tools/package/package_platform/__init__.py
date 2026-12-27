"""The host of a package build."""
import platform

host = f"{platform.system()} {platform.machine()}"
# The package needs codesign and hdiutil, and its wheel has the tag macosx_14_0_arm64.
builds_dmg = host == "Darwin arm64"

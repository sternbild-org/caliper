"""Report unused imports and unreachable code in tracked Python files.

Run Vulture once over the checkout because modules can share imported names.
Input errors and either type of finding fail the check.
"""
import os
import subprocess

from vulture import Vulture


def main() -> int:
    paths = subprocess.check_output(["git", "ls-files", "-z", "--", "*.py"])
    scan = Vulture()
    scan.scavenge(os.fsdecode(paths).split("\0")[:-1])
    # Callbacks and fixtures can require arguments that the body never reads.
    # Vulture gives these arguments the same confidence as unreachable code.
    findings = scan.unused_imports + scan.unreachable_code
    for item in findings:
        print(item.get_report())
    return scan.exit_code or int(bool(findings))


if __name__ == "__main__":
    raise SystemExit(main())

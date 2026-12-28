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
    # Check imports because F401 comments can identify uses that Vulture misses, such as pytest fixture registration.
    # Select unreachable code by type because Vulture gives unused callback arguments the same confidence.
    # For example, MkDocs passes page to on_post_page even when the hook ignores it.
    findings = scan.unused_imports + scan.unreachable_code
    for item in findings:
        print(item.get_report())
    return scan.exit_code or int(bool(findings))


if __name__ == "__main__":
    raise SystemExit(main())

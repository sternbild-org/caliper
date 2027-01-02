"""Compare full CTest registrations and reject additions to the open differences."""

import argparse
import json
import tomllib
from pathlib import Path

from tools.boundaries import git_base
from tools.registry.registry import load_registry

OPEN = Path("tools/ci/open_system_tests.toml")


def open_tests(text):
    """A row belongs to one test on one system. Even an empty list stays in the tree."""
    data = tomllib.loads(text)
    if data.keys() != {"tests"} or not isinstance(data["tests"], list):
        raise ValueError(f"{OPEN}: expected a tests array")
    names = {}
    for row in data["tests"]:
        if not isinstance(row, dict) or row.keys() != {"name", "system", "state"}:
            raise ValueError(f"{OPEN}: expected name, system and state")
        name = row["name"]
        if not isinstance(name, str) or not name.strip() or name in names:
            raise ValueError(f"{OPEN}: empty or duplicate name {name!r}")
        if row["system"] not in ("macOS", "Linux") or row["state"] != "open":
            raise ValueError(f"{OPEN}: {name} needs macOS or Linux and state open")
        names[name] = row["system"]
    return names


def base_tests(root, base):
    commit = git_base.resolve(root, base, "system differences")
    # Only the change that introduces the check has no list at its base.
    if not git_base.git(root, "ls-tree", commit, "--", str(OPEN)):
        return None
    return open_tests(git_base.git(root, "show", f"{commit}:{OPEN.as_posix()}").decode())


def declared_tests(rows):
    declared = {}
    for row in rows:
        declared.update(dict.fromkeys(row.get("mac_tests", []), "macOS"))
        declared.update(dict.fromkeys(row.get("linux_tests", []), "Linux"))
    return declared


def system_issues(mac, linux, root=Path("."), previous=None):
    """Each exclusive registration has exactly one owner, with the correct system."""
    mac, linux = set(mac), set(linux)
    if not mac or not linux:
        raise ValueError("Both full CTest inventories must contain tests")
    opened = open_tests((root / OPEN).read_text(encoding="utf-8"))
    if previous is not None:
        # A removal cannot pay for another name or a change of system.
        for name, system in sorted(opened.items() - previous.items()):
            yield f"{OPEN}: new open difference on {system}: {name}"

    rows = load_registry(root, "system_differences").get("difference", [])
    declared = declared_tests(rows)
    common = mac & linux
    for row in rows:
        if "shared" in row and row["shared"] not in common:
            yield f"{row['behavior']}: both systems must register {row['shared']}"
    for name in sorted(opened.keys() & declared.keys()):
        yield f"{OPEN}: remove {name}, it has a declared reason"

    expected = opened | declared
    for system, exclusive in (("macOS", mac - linux), ("Linux", linux - mac)):
        for name in sorted(exclusive):
            if name not in expected:
                yield f"{system} only: {name}"
            elif expected[name] != system:
                yield f"{name}: registered on {system}, listed on {expected[name]}"
    for name in sorted(expected.keys() - mac - linux):
        yield f"Unknown test: {name}"
    for name in sorted(expected.keys() & mac & linux):
        yield f"Both systems: {name}"


def full_inventories(root=Path(".")):
    folder = root / "tools/ci"
    mac = json.loads((folder / "ctest-macos.gen.json").read_text())
    release = json.loads((folder / "ctest-release.gen.json").read_text())
    clang = json.loads((folder / "ctest-clang.gen.json").read_text())
    # The GNU release supplies the native gates. Clang can register extra diagnostics.
    if not release["tests"] or release["tests"].keys() & set(clang["additional"]):
        raise ValueError("Check the Linux release and Clang inventories")
    return mac, release, release["tests"].keys() | set(clang["additional"])


def check(root, previous=None):
    mac, _, linux = full_inventories(root)
    issues = list(system_issues(mac["tests"], linux, root, previous))
    if issues:
        raise SystemExit("\n".join(issues))
    print(f"Full CTest inventories: {len(mac['tests'])} macOS, {len(linux)} Linux")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base", help="base commit, by default the merge base with origin/main")
    args = parser.parse_args()
    try:
        check(Path("."), base_tests(Path("."), args.base))
    except (OSError, ValueError) as error:
        raise SystemExit(str(error)) from error

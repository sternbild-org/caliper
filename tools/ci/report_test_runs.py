"""List product files without a registered test by module.

Run from the checkout root. Use the build and Reach of Checks inventories
of the same revision. A finding is information and does not fail the command.
"""

import argparse
import json
import subprocess
import tomllib
from collections import defaultdict
from pathlib import Path

from tools.ci import check_cmake_membership as cmake
from tools.ci import check_reach
from tools.docs.readers.module_map import is_test
from tools.navigation.module_map import module_path


def registrations(inventory):
    """Use CTest names and the collector's pytest, Playwright and Node selections."""
    tests = set()
    for section in ("native", "scripts"):
        for file, names in inventory[section].items():
            if any(name in inventory["tests"] for name in names):
                tests.add(Path(file))
    for case, jobs in inventory.get("suites", {}).items():
        if jobs:
            tests.add(Path(case.partition(":")[0]))
    return tests


def package_sources():
    """Ask the wheel configuration and TypeScript compiler for package membership."""
    package = tomllib.loads(Path("pyproject.toml").read_text())["tool"]["scikit-build"]
    for folder in package["wheel"]["packages"]:
        yield from map(Path, check_reach.tracked(f"{folder}/*.py"))

    for workspace in json.loads(Path("package.json").read_text())["workspaces"]:
        config = subprocess.check_output(
            ["node", "node_modules/typescript/bin/tsc", "--showConfig", "-p", workspace], text=True
        )
        for name in json.loads(config)["files"]:
            file = Path(workspace, name)
            if file.suffix == ".ts" and file.name != "playwright.config.ts" and not is_test(file):
                yield file


def product(file):
    return len(file.parts) > 1 and file.parts[0] in {"src", "sdk", "web"} and not is_test(file)


def module(file):
    # Product paths already identify a layer. The module map owns the CLI and adapter exceptions.
    return module_path(file, {file.parts[1]})


def candidate_tests(file):
    if file.parts[:2] == ("web", "wasm"):
        return {Path("web/wasm/test") / f"test_{file.name}"}
    folder = module(file) / ("test" if file.parts[0] == "web" else "tests")
    if file.suffix == ".py":
        return {folder / f"test_{file.stem.removeprefix('_')}.py"}
    if file.suffix == ".ts":
        return {folder / f"{file.stem}.{kind}.ts" for kind in ("spec", "node")}
    if file.parent.name == "platform":
        folder /= "platform"
    return {folder / f"test_{file.name}"}


def file_gaps(files, registered, tracked):
    """A shared test name cannot identify one of several package components."""
    owners = defaultdict(set)
    for file in files:
        for test in candidate_tests(file):
            owners[test].add(file)
    for file in sorted(files):
        names = candidate_tests(file)
        if file.name == "__init__.py" or file == Path("sdk/js/index.ts"):
            yield file, "Open case (public interface)"
        elif file.name.endswith(".d.ts") or file.suffix in {".wgsl", ".luau", ".rs", ".comp"}:
            yield file, "Open case (no separate test name rule)"
        elif any(len(owners[name]) > 1 for name in names & tracked):
            yield file, "Open case (shared test name)"
        elif names & registered:
            continue
        elif names & tracked:
            yield file, "Test file outside the registrations"
        else:
            yield file, "No test file"


def file_report(builds, folder, tracked):
    tests = set()
    collector = False
    for job in check_reach.JOBS:
        path = folder / f"{job}.json"
        if not path.is_file():
            print(f"Gap in test registrations — {path}")
            continue
        inventory = json.loads(path.read_text())
        tests.update(registrations(inventory))
        collector |= "suites" in inventory

    files = set()
    for build in builds:
        # A path list is the portable output of check_cmake_membership.py --build.
        members = cmake.members(build) if build.is_dir() else map(Path, build.read_text().splitlines())
        files.update(file for file in members if file.suffix in cmake.UNITS | {".wgsl", ".luau", ".rs", ".comp"})
    if not builds:
        print("Gap in native files — no CMake inventory")
    if collector:
        files.update(package_sources())
    else:
        print("Gap in package tests — no pytest, Playwright or Node inventory")
    products = {file for file in files & tracked if product(file)}
    yield from file_gaps(products, tests & tracked, tracked)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", action="append", type=Path, default=[],
                        help="CMake build folder or exported membership list. Repeat for other builds.")
    parser.add_argument("--reach", type=Path, required=True, help="Folder of Reach of Checks inventories.")
    args = parser.parse_args()
    tracked = set(map(Path, check_reach.tracked("src", "sdk", "web")))
    rows = defaultdict(list)
    for file, reason in file_report(args.build, args.reach, tracked):
        rows[module(file)].append(f"{reason} — {file}")
    for folder, lines in sorted(rows.items()):
        print(folder)
        for line in lines:
            print(f"  {line}")


if __name__ == "__main__":
    main()

"""List product files without a registered test and definitions without a run.

Run from the checkout root. Use the build and Reach of Checks inventories
of the same revision. A finding is information and does not fail the command.
"""

import argparse
import csv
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
    name = f"test_{file.name}"
    if file.parent.name == "platform":
        return {folder / "platform" / name, folder / name}
    return {folder / name}


def file_gaps(files, registered, tracked, *, complete):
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
            # A platform absent from this report can own the matching test.
            yield file, "Test file outside the registrations" if complete else "Open case (incomplete registrations)"
        else:
            yield file, "No test file"


def file_report(builds, folder, tracked):
    tests = set()
    collector = False
    complete = bool(folder)
    for job in check_reach.JOBS if folder else ():
        path = folder / f"{job}.json"
        if not path.is_file():
            print(f"Gap in test registrations — {path}")
            complete = False
            continue
        inventory = json.loads(path.read_text())
        tests.update(registrations(inventory))
        collector |= "suites" in inventory

    if not folder:
        print("Gap in test registrations — no Reach of Checks inventories")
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
    yield from file_gaps(products, tests & tracked, tracked, complete=complete)


def native_definitions(exports):
    """An instantiation with a hit proves a run of the shared definition."""
    bodies = {}
    for export in exports:
        for function in export["functions"]:
            if not function["regions"]:
                continue
            region = function["regions"][0]
            file = Path(function["filenames"][region[5]])
            # LLVM supplies the source range and the file index before any macro expansions.
            # Distinct functions can have the same expansion point but no body range.
            key = (file, *region[:4], function["name"] if region[:2] == region[2:4] else None)
            name, ran = bodies.get(key, (function["name"], False))
            bodies[key] = name, ran or function["count"] > 0
    for (file, line, column, *_), (name, ran) in bodies.items():
        if not ran:
            yield file, line, column, name, "No run"


def python_definitions(data):
    for path, entry in data["files"].items():
        for name, function in entry["functions"].items():
            # coverage.py gives module code an empty name. A one-line definition
            # has no distinct body statement to separate a call from an import.
            if not name:
                continue
            line = function["start_line"]
            executed = function["executed_lines"]
            missing = function["missing_lines"]
            if line in executed or line in missing or not (executed or missing):
                yield Path(path), line, 0, name, "Coverage gap"
            elif not executed:
                yield Path(path), line, 0, name, "No run"


def table_definitions(path):
    """Read the existing never-run table. A file profile can lack a definition counter."""
    evidence = {}
    detail = path.parent / "results/definition-evidence.tsv"
    mac = path.name == "never-run-mac.tsv"
    if mac and detail.is_file():
        with detail.open(encoding="utf-8") as source:
            evidence = {int(row["mac_id"]): row["evidence"] for row in csv.DictReader(source, delimiter="\t")}
    with path.open(encoding="utf-8") as source:
        rows = csv.DictReader(source, delimiter="\t", quoting=csv.QUOTE_NONE)
        for number, row in enumerate(rows, 1):
            if row["search"] == "Test diagnostic lambda":
                continue
            status = row["evidence"]
            if mac and status == "Profile present":
                status = evidence.get(number)
            recorded = status in {"File traced", "Profile present", "Counter present"}
            yield (Path(row["file"]), int(row["first_line"]), int(row["column"]), row["function"],
                   "No run" if recorded else "Coverage gap")


def coverage_report(paths, tracked):
    """Read full exports. Summary reports have no function records."""
    if not paths:
        print("Coverage gap — no report supplied")
    native = []
    definitions = []
    for path in paths:
        if not path.is_file():
            print(f"Coverage gap — {path}")
            continue
        if path.suffix == ".tsv":
            definitions.extend(table_definitions(path))
            continue
        data = json.loads(path.read_text(encoding="utf-8"))
        if data.get("type") == "llvm.coverage.json.export":
            entries = data["data"]
            if entries and all("functions" in entry for entry in entries):
                native.extend(entries)
                continue
        elif "files" in data:
            entries = data["files"].values()
            if entries and all("functions" in entry for entry in entries):
                definitions.extend(python_definitions(data))
                continue
        print(f"Coverage gap — {path} has no function inventory")

    definitions.extend(native_definitions(native))
    for file, line, column, name, result in definitions:
        if file.is_absolute():
            file = file.resolve()
            if not file.is_relative_to(Path.cwd()):
                continue
            file = file.relative_to(Path.cwd())
        if not product(file):
            continue
        if file not in tracked:
            print(f"Coverage gap — {file} is outside this revision")
            continue
        location = f"{file}:{line}" + (f":{column}" if column else "")
        yield file, f"{result} — {location} {name}"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", action="append", type=Path, default=[],
                        help="CMake build folder or exported membership list. Repeat for other builds.")
    parser.add_argument("--reach", type=Path, help="Folder of Reach of Checks inventories.")
    parser.add_argument("--coverage", action="append", type=Path, default=[],
                        help="llvm-cov export JSON, coverage.py JSON or a never-run TSV. Repeat for each input.")
    args = parser.parse_args()
    tracked = set(map(Path, check_reach.tracked("src", "sdk", "web")))
    rows = defaultdict(list)
    for file, reason in file_report(args.build, args.reach, tracked):
        rows[module(file)].append(f"{reason} — {file}")
    for file, line in coverage_report(args.coverage, tracked):
        rows[module(file)].append(line)
    for folder, lines in sorted(rows.items()):
        print(folder)
        for line in sorted(lines):
            print(f"  {line}")


if __name__ == "__main__":
    main()

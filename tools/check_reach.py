#!/usr/bin/env python3
"""Join the native jobs' CTest inventories and results with the other lane selectors.

Each runner writes names only. The report compares them with the tests in the
checkout. It needs neither the binaries nor access to another workflow run.
"""
from __future__ import annotations

import json
import os
import re
import shlex
import subprocess
import sys
import unittest
from collections import defaultdict
from pathlib import Path

from ctest_summary import read_results

# The jobs of Build that record an inventory, with the platform of each job. The CTest run and the
# Python suites of the Mac have a job each, and both register the tests of one release build.
JOBS = {"macos-native": "macos", "macos-python": "macos", "windows": "windows", "linux": "linux"}


def tracked(*patterns):
    return subprocess.check_output(["git", "ls-files", "--", *patterns], text=True).splitlines()


def workflows():
    import yaml

    for path in Path(".github/workflows").glob("*.yml"):
        data = yaml.load(path.read_text(), Loader=yaml.BaseLoader)
        for job, spec in data["jobs"].items():
            for step in spec.get("steps", []):
                if step.get("if") != "false" and "run" in step:
                    yield f'{data["name"]} / {job}', step["run"].replace("\\\n", " ")


def presets(config, steps):
    """A hidden preset reaches the same jobs as the presets that inherit it."""
    for kind, command in (("configure", "cmake"), ("build", "cmake --build"), ("test", "ctest")):
        declared = {p["name"]: p for p in config[kind + "Presets"]}
        jobs = defaultdict(set)
        for job, script in steps:
            for name in re.findall(rf'(?m)^\s*{command}\s+--preset[= ]+([\w.-]+)', script):
                pending = [name]
                while pending:
                    current = pending.pop()
                    if job in jobs[current]:
                        continue
                    jobs[current].add(job)
                    parents = declared[current].get("inherits", [])
                    pending.extend([parents] if isinstance(parents, str) else parents)
        for name in declared:
            yield f"{kind} preset {name}", sorted(jobs[name])


def python_cases(args):
    """Let pytest apply its own collection hooks, parameter IDs and marker expression."""
    cmd = [sys.executable, "-m", "pytest", "--collect-only", "-q", "-p", "no:cacheprovider", *args]
    result = subprocess.run(cmd, capture_output=True, text=True)
    cases = {line for line in result.stdout.splitlines() if re.match(r"^[\w./-]+\.py::", line)}
    if result.returncode or not cases:
        raise SystemExit(result.stdout + result.stderr)
    return cases


def browser_cases(workspace, args):
    # Playwright uses the file, source location and title to identify a case
    # across projects. Its list reporter includes the project before the first separator.
    cmd = ["npx", "--no-install", "playwright", "test", "--list", "--reporter=list", *args]
    listing = subprocess.check_output(cmd, cwd=workspace, text=True, env=dict(os.environ, CI="true", FORCE_COLOR="0"))
    cases = {line.split(" › ", 1)[1] for line in listing.splitlines() if " › " in line}
    if not cases:
        raise SystemExit(f"No Playwright cases for {args}")
    return cases


def browser_suites(steps):
    """Apply the workspace and lane selectors without running workflow commands."""
    roots = {"web": "web/test/", "sdk/js": "sdk/js/tests/"}
    covered = defaultdict(set)
    for workspace, root in roots.items():
        for case in browser_cases(workspace, []):
            covered[root + case]

    # The browser workflow selects both packages on a merge and only web at night.
    # The native jobs run Playwright directly in web with their own fixtures.
    choice = re.compile(r"\$\{\{ inputs\.nightly && '([^']+)' \|\| '([^']+)' \}\}")
    for job, script in steps:
        for line in script.splitlines():
            if "npm run test:browser " not in line and "npx playwright test " not in line:
                continue
            for branch in (1, 2) if choice.search(line) else (1,):
                command = choice.sub(lambda match: match[branch], line).split("|")[0]
                if "npm run test:browser " in command:
                    flags, args = command.split("npm run test:browser ", 1)[1].split(" -- ", 1)
                    packages = list(roots) if flags == "--workspaces" else [flags.removeprefix("--workspace ")]
                else:
                    packages = ["web"]
                    args = command.split("npx playwright test ", 1)[1]
                selection = [arg for arg in shlex.split(args) if not arg.startswith(("--reporter=", "--output=", "--trace="))]
                lane = "nightly" if "--grep" in selection else "merge"
                for workspace in packages:
                    for case in browser_cases(workspace, selection):
                        covered[roots[workspace] + case].add(f"{job} ({lane})")

    # A spec can import a suite from outside testDir. Its cases carry the
    # locations of their definitions. Ask Playwright which ones the spec owns.
    listed = {case.partition(":")[0] for case in covered}
    for workspace, root in roots.items():
        for path in set(tracked(root + "*.spec.ts")) - listed:
            for case in browser_cases(workspace, [Path(path).name]):
                covered[path].update(covered[root + case])
    return covered


def unit_cases(suite):
    for test in suite:
        if isinstance(test, unittest.TestSuite):
            yield from unit_cases(test)
        else:
            yield test.id()


def unit_selection(line):
    """Read the file selectors without a shell or imports of another job's linters."""
    command, _, args = line.partition(" -m unittest ")
    if command.strip() in ("python", "python3"):
        for arg in shlex.split(args):
            if arg.endswith(".py"):
                yield arg
        return

    files, _, runner = command.partition("|")
    selector = shlex.split(files)
    if (selector[:4] != ["git", "ls-files", "-z", "--"]
            or shlex.split(runner) != ["xargs", "-0", "-r", "python"]):
        raise SystemExit(f"Unknown unittest selector: {line}")
    # Match the import path of python -m unittest at the repository root.
    sys.path.insert(0, str(Path.cwd()))
    loader = unittest.TestLoader()
    paths = tracked(*selector[4:])
    modules = [path.removesuffix(".py").replace("/", ".") for path in paths]
    suite = loader.loadTestsFromNames(modules)
    if loader.errors or not suite.countTestCases():
        raise SystemExit(loader.errors or f"No tests for {files}")
    for case in unit_cases(suite):
        # A suite can import cases from a sibling under its short module name.
        module, cls, method = case.rsplit(".", 2)
        path = Path(sys.modules[module].__file__).resolve().relative_to(Path.cwd())
        yield f"{path.as_posix()}::{cls}.{method}"


def other_suites(sidecar):
    """Collect in the Mac environment after the native Python modules and browser packages exist."""
    steps = list(workflows())
    rows = dict(presets(json.loads(Path("CMakePresets.json").read_text()), steps))
    covered = defaultdict(set)
    roots_seen = set()
    for job, script in steps:
        for line in script.splitlines():
            if " -m pytest " in line:
                args = shlex.split(line.split(" -m pytest ", 1)[1])
                roots = [arg for arg in args if Path(arg).is_dir()]
                roots_seen.update(roots)
                roots.extend(arg for arg in args if arg.endswith(".py") and Path(arg).is_file())
                expr = ["-m", args[args.index("-m") + 1]] if "-m" in args else []
                for case in python_cases(roots + expr):
                    covered[case].add(job)
            elif " -m unittest " in line:
                for case in unit_selection(line):
                    covered[case].add(job)
            elif line.strip().startswith(("python tests/", "python3 tests/")):
                covered[shlex.split(line)[1]].add(job)
            elif line.strip().startswith("cargo test "):
                args = shlex.split(line)
                covered[args[args.index("--manifest-path") + 1]].add(job)
    for root, name in sidecar.items():
        for case in python_cases([root]):
            covered[case].add(f"Build / macos-python ({name})")
    # Collect the full suite independently of workflow filters. Only marked
    # device, notebook, timing and display cases have a local Python gate.
    for root in sorted(roots_seen):
        for case in python_cases([root]):
            covered[case]
    local_roots = ["sdk/python/tests", "tests/acceptance", "tests/commands/interp"]
    # The Spark has one GPU. These tests check device mismatches across two.
    multi_gpu = python_cases([*local_roots, "-m", "gpu(devices=2)"])
    for case in python_cases([*local_roots, "-m", "gpu or window or notebook or timing"]):
        if case in multi_gpu:
            covered[case].add("Local Python (two CUDA devices)")
        elif "cuda" in case.lower():
            covered[case].add("Local Python (DGX Spark)")
        else:
            covered[case].add("Local Python (Mac)")
    for path in Path("tests/interface/headless").glob("test_*.py"):
        covered[path.as_posix()].add("Local notebook (Mac)")

    covered.update(browser_suites(steps))
    rows.update((case, sorted(jobs)) for case, jobs in covered.items())
    return rows


def record(build):
    job = os.environ["GITHUB_JOB"]
    temp = Path(os.environ["RUNNER_TEMP"])
    listing = subprocess.check_output(["ctest", "--test-dir", build, "--show-only=json-v1"])
    build = build.resolve()
    registered = {}
    scripts = defaultdict(list)
    sidecar = {}
    executables = defaultdict(list)
    for test in json.loads(listing)["tests"]:
        props = {p["name"]: p["value"] for p in test["properties"]}
        name = test["name"]
        if props.get("DISABLED"):
            raise SystemExit(f"Disabled test: {name}")
        registered[name] = props.get("LABELS", [])
        command = test.get("command", [])
        # A driver can receive the compiled target as an argument. CTest
        # expands the target path in both direct and wrapped commands.
        for arg in command:
            binary = Path(arg)
            if binary.is_relative_to(build) and binary.suffix.lower() in ("", ".exe"):
                executables[binary.stem].append(name)
            if not arg.endswith((".py", ".cmake", "/tests", "\\tests")):
                continue
            path = Path(arg).resolve()
            if path.is_relative_to(Path.cwd()):
                if path.is_file():
                    scripts[path.relative_to(Path.cwd()).as_posix()].append(name)
                elif path.is_dir() and "pytest" in test["command"]:
                    sidecar[path.relative_to(Path.cwd()).as_posix()] = name
    results = read_results(temp / "ctest-junit")
    for project in (temp / "instruments/build").glob("*"):
        results.update(read_results(project))
    if not registered or not any(state == "passed" for state, _ in results.values()):
        raise SystemExit(f"No CTest inventory or results from {job}")
    native = defaultdict(list)
    for unit in json.loads((build / "compile_commands.json").read_text()):
        # Ninja names the CMake target in each object path.
        target = re.search(r"CMakeFiles/([^/]+)\.dir/", unit["command"].replace("\\", "/"))
        path = Path(unit["file"])
        if target and target[1] in executables and path.is_relative_to(Path.cwd()):
            native[path.relative_to(Path.cwd()).as_posix()].extend(executables[target[1]])
    for name, (state, reason) in results.items():
        if state == "not run" and not re.search(r"GPU|Metal|MPS|Vulkan|renderer", reason, re.I):
            raise SystemExit(f"{name} skipped without a hardware reason: {reason}")
    data = dict(tests=registered, scripts=scripts, native=native, results={n: r[0] for n, r in results.items()})
    # Only this job holds the Python modules and browser packages that the collection imports.
    if job == "macos-python":
        data["suites"] = other_suites(sidecar)
        data["nightly"] = [job for job, script in workflows()
                           if re.search(r"(?m)^\s*ctest .* -L '\^nightly\$'", script)]
    (temp / f"{job}.json").write_text(json.dumps(data))


def report(folder):
    rows = defaultdict(set)
    scripts = defaultdict(set)
    sources = defaultdict(set)
    inventories = {job: json.loads((folder / f"{job}.json").read_text()) for job in JOBS}
    # At night the jobs of one platform divide its nightly tests by name, thus the platform is the lane.
    nightly = {JOBS.get(name.removeprefix("Build / ")) for data in inventories.values() for name in data.get("nightly", [])}
    for job, platform in JOBS.items():
        data = inventories[job]
        for script, names in data["scripts"].items():
            scripts[script].update(names)
        for name, labels in data["tests"].items():
            checks = rows[name]
            if "acceptance" in labels and platform == "macos":
                checks.add("Local real model (Mac)")
            if "device" in labels and platform == "linux":
                checks.add("DGX Spark")
            if "nightly" in labels and platform in nightly:
                checks.add(f"Build / {platform} (nightly)")
        for name, status in data["results"].items():
            if status == "passed":
                rows[name].add(f"Build / {job}")
            elif status == "not run":
                rows[name].add(f"Local GPU ({platform})")
        for path, names in data["native"].items():
            # A suite can compile different sources on each platform. A Mac
            # pass for a mixed suite cannot cover its Windows source files.
            for test in names:
                for gate in rows[test]:
                    if f" / {platform}" in gate or f"({platform})" in gate:
                        sources[path].add(gate)
        for name, checks in data.get("suites", {}).items():
            rows[name].update(checks)
    for script, names in scripts.items():
        for name in names:
            rows[script].update(rows[name])

    # Some device and package tests exist only in local configurations.
    # Their CMake labels are also the selectors of the local CTest commands.
    local = defaultdict(set)
    for path in tracked("*CMakeLists.txt", "*.cmake"):
        source = re.sub(r"(?m)^\s*#.*$", "", Path(path).read_text())
        # Include test executables that only a local configuration builds.
        for target, files in re.findall(r"(?:target_sources|add_executable)\((\w+)\s+([^)]+)\)", source):
            for src in re.findall(r"[^\s\"]+\.(?:cpp|mm)\b", files):
                src = src.replace("${CMAKE_SOURCE_DIR}/", str(Path.cwd()) + "/")
                full = (Path(path).parent / src).resolve()
                if full.is_relative_to(Path.cwd()) and full.is_file():
                    relative = full.relative_to(Path.cwd()).as_posix()
                    if relative not in sources:
                        # An external SDK consumer runs from its directory's
                        # CTest driver, outside the native compilation database.
                        driver = (Path(path).parent / "run.cmake").as_posix()
                        local[relative].update(scripts.get(driver, [target]))
        for name in re.findall(r"\badd_test\(\s*NAME\s+([\w.-]+)\s", source):
            rows[name]
        for name, labels in re.findall(r'set_tests_properties\((\w+)\s+PROPERTIES\s+LABELS\s+"([^"]+)"', source):
            for label, gate in (("spark", "DGX Spark"), ("packaged", "Packaged Mac")):
                if label in labels.split(";"):
                    rows[name].add(gate)
    # A file outside every discovery root must fail too.
    for path in tracked("*.cpp", "*.mm"):
        if not re.search(r"^\s*(?:DOCTEST_)?TEST_CASE(?:_FIXTURE|_TEMPLATE)?\(", Path(path).read_text(), re.M):
            continue
        checks = rows[path]
        checks.update(sources[path])
        for test in local[path]:
            gates = rows.get(test, set())
            # Device-specific sources of a mixed target are absent from
            # the hosted compilation databases. Only Spark builds them.
            if "DGX Spark" in gates:
                checks.add("DGX Spark")
            else:
                checks.update(gates)
    listed = {name.partition(":")[0] for name in rows}
    for path in tracked("test_*.py", "*/test_*.py", "*_test.py", "*.spec.ts", "*/Cargo.toml"):
        if path.endswith("Cargo.toml") and not any("#[test]" in f.read_text() for f in Path(path).parent.rglob("*.rs")):
            continue
        if path not in listed:
            rows[path]
    missing = [name for name in rows if not rows[name]]
    if missing:
        raise SystemExit("No check reaches:\n" + "\n".join(sorted(missing)))
    print("## Reach of Checks\n\n| Preset or Test | Job, Lane or Local Gate |\n|---|---|")
    for name, checks in sorted(rows.items()):
        cell = name.replace("|", r"\|").replace("`", "&#96;")
        print(f"| `{cell}` | {', '.join(sorted(checks))} |")


if __name__ == "__main__":
    import argparse

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["record", "report"])
    parser.add_argument("folder", type=Path)
    args = parser.parse_args()
    (record if args.action == "record" else report)(args.folder)

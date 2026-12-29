#!/usr/bin/env python3
"""Join the native jobs' CTest inventories and results with the other lane selectors.

The build exports portable CTest lists for the documentation. The report uses
the same registrations and the results from each job of one workflow run.
"""
from __future__ import annotations

import ast
import json
import os
import re
import shlex
import subprocess
import sys
from collections import defaultdict
from pathlib import Path

if __package__:
    from .caliper_py_tests import SELECTIONS
    from .ctest_summary import read_results
else:
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
    from caliper_py_tests import SELECTIONS
    from ctest_summary import read_results

# The jobs of the Build workflow that run tests, each with its platform. The job ID names the inventory file.
JOBS = {"macos-release": "macos", "macos-long": "macos", "windows": "windows", "linux": "linux", "sender": "linux"}
# This job has the native Python modules and the browser packages. Thus it collects the suites outside CTest.
COLLECTOR = "macos-release"
BROWSER_ROOTS = {"web": "web/test/", "sdk/js": "sdk/js/tests/"}
WEB_PROJECT = "web Playwright project "
PYTHON = r'(?:python3?|"\$CALIPER_PYTHON"|"[^"]*/bin/python3?")'


def tracked(*patterns):
    return subprocess.check_output(["git", "ls-files", "--", *patterns], text=True).splitlines()


def workflows(root=Path("."), sources=None):
    from tools.ci.workflow_jobs import declarations

    for _, _, job, spec, steps in declarations(root, sources):
        if spec.get("if") != "false":
            for step in steps:
                if "run" in step:
                    yield job, step.get("working-directory", "."), "\n".join(command_lines(step["run"]))


def command_lines(step):
    """Find command boundaries before joining continuations. A comment ends at its newline."""
    lines = step.split("\n")
    commands = shlex.shlex(step + "\n", posix=True)
    commands.whitespace = "\n"
    commands.whitespace_split = True
    depth = 0
    for command in commands:
        # The lexer points at the next line. Recover the original quotes for argument splitting.
        end = commands.lineno - 1
        start = end - command.count("\n") - 1
        line = "\n".join(lines[start:end]).replace("\\\n", "")
        if "\n" in line:
            continue
        # A helper's first command can share the line with its opening brace.
        if re.match(r"\s*(?:(?:function\s+)?[\w.-]+\s*\(\s*\)|function\s+[\w.-]+)?\s*\{(?:\s|$)", line):
            depth += 1
        if "<<" in command:
            # A here document can contain arbitrary text. Resume only at a literal delimiter.
            marker = re.search(r"<<(-?)\s*(\w+)(?:\s|$)", command)
            if not marker or command.count("<<") != 1:
                return
            for body_line in commands.instream:
                commands.lineno += 1
                if marker[1]:
                    body_line = body_line.lstrip("\t")
                if body_line.rstrip("\n") == marker[2]:
                    break
            continue
        if depth:
            if re.search(r"(?:^|;)\s*}\s*$", command):
                depth -= 1
        else:
            yield line


def direct_commands(step, pattern):
    """Read only direct invocations from the workflow step."""
    for line in command_lines(step):
        if re.match(pattern, line):
            # Actions evaluates expressions before the shell starts. Keep each
            # value opaque so its operators and file names cannot become arguments.
            literal = re.sub(r"\$\{\{(?:'[^']*'|[^'])*?}}", "${{...}}", line)
            yield shlex.split(literal, comments=True)


def cmake_commands(step):
    yield from direct_commands(step, r"(cmake|ctest|cpack)(?:\s|$)")


def presets(config, steps):
    """Follow the preset argument of each command and its same-kind inheritance."""
    commands = {("cmake",): "configure", ("cmake", "--build"): "build", ("ctest",): "test",
                ("cpack",): "package", ("cmake", "--workflow"): "workflow"}
    selected = defaultdict(set)
    for job, script in steps:
        for args in cmake_commands(script):
            for i, arg in enumerate(args):
                if arg == "--preset" or arg.startswith("--preset="):
                    kind = commands.get(tuple(args[:i]))
                    if kind:
                        name = args[i + 1] if arg == "--preset" else arg.partition("=")[2]
                        selected[kind, name].add(job)
                    break

    for kind in commands.values():
        entries = config.get(kind + "Presets", [])
        declared = {entry["name"]: entry for entry in entries}
        if len(declared) != len(entries):
            raise ValueError(f"duplicate {kind} preset")
        jobs = defaultdict(set)
        for (target, name), checks in selected.items():
            if kind != target:
                continue
            pending = [name]
            while pending:
                current = pending.pop()
                if current not in declared:
                    raise ValueError(f"unknown {kind} preset {current}")
                if checks <= jobs[current]:
                    continue
                jobs[current].update(checks)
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
    cases = {line.strip() for line in listing.splitlines() if " › " in line}
    if not cases:
        raise SystemExit(f"No Playwright cases for {args}")
    return cases


def fixture_commands(script, invocation):
    """Parity steps set fixture paths before the command and pipe the result to tee."""
    for args in direct_commands(script, rf"(?:\w+=\S+\s+)*(?:{invocation})"):
        while args and re.match(r"\w+=", args[0]):
            args.pop(0)
        if "|" in args:
            args = args[:args.index("|")]
        if args and not any(re.search(r"[;&<>`]|\$\(", arg) for arg in args):
            yield args


def browser_selections(script, directory=None):
    """Share the direct Playwright selectors between case collection and the file table."""
    for args in fixture_commands(script, r"(?:npx playwright test|npm run test:browser)\s"):
        match args:
            case ["npx", "playwright", "test", *selection]:
                # Native jobs launch Playwright in web with their own fixtures.
                yield directory or "web", selection
            case ["npm", "run", "test:browser", "--workspaces", "--", *selection]:
                for workspace in BROWSER_ROOTS:
                    yield workspace, selection
            case ["npm", "run", "test:browser", "--workspace", workspace, "--", *selection]:
                yield workspace, selection


def browser_suites(steps):
    """Apply the workspace and tag selectors without running workflow commands."""
    covered = defaultdict(set)

    def collect(workspace, args, jobs):
        for entry in browser_cases(workspace, args):
            # A case can run on another project. Track the web projects separately
            # because each selects its own renderer or browser options.
            project, case = browser_entry(entry)
            if project and workspace == "web":
                covered[WEB_PROJECT + project].update(jobs)
            covered[BROWSER_ROOTS[workspace] + case].update(jobs)

    for workspace in BROWSER_ROOTS:
        collect(workspace, [], ())

    for job, script in steps:
        for workspace, args in browser_selections(script):
            selection = [arg for arg in args if not arg.startswith(("--reporter=", "--output=", "--trace="))]
            collect(workspace, selection, [job])

    # A spec can import a suite from outside testDir. Its cases carry the
    # locations of their definitions. Ask Playwright which ones the spec owns.
    listed = {case.partition(":")[0] for case in covered}
    for workspace, root in BROWSER_ROOTS.items():
        for path in set(tracked(root + "*.spec.ts")) - listed:
            for entry in browser_cases(workspace, [Path(path).name]):
                _, case = browser_entry(entry)
                covered[path].update(covered[root + case])
    return covered


def browser_entry(entry):
    # The list reporter omits the bracketed prefix for an unnamed project.
    prefix, separator, case = entry.partition(" › ")
    if separator and prefix.startswith("[") and prefix.endswith("]"):
        return prefix[1:-1], case
    return "", entry


def node_files(root):
    """Follow npm test through the workspaces to the input globs of esbuild."""
    package = json.loads((root / "package.json").read_text())
    if package["scripts"].get("test") != "npm test --workspaces":
        return
    for workspace in package["workspaces"]:
        folder = root / workspace
        script = json.loads((folder / "package.json").read_text())["scripts"].get("test", "")
        build, _, run = script.partition("&&")
        if build.startswith("esbuild ") and run.strip().startswith("node --test "):
            for pattern in shlex.split(build):
                if pattern.endswith(".node.ts"):
                    for path in folder.glob(pattern):
                        yield path.relative_to(root).as_posix()


def unit_cases(suite):
    """List the cases of a suite, given by the Git pathspecs of its files, from the source."""
    # An import would need each package of the job that runs the suite. The path rule lets a change of only docs
    # skip the native jobs, thus such a change must not add a package to them.
    for path in tracked(*suite):
        source = ast.parse(Path(path).read_text())
        classes = {node.name: node for node in source.body if isinstance(node, ast.ClassDef)}
        for name, cls in classes.items():
            bases = [ast.unparse(base) for base in cls.bases]
            if not {"unittest.TestCase", "TestCase"}.intersection(bases):
                continue
            # A class also runs the tests of its mixins.
            for owner in [cls, *(classes[base] for base in bases if base in classes)]:
                for item in owner.body:
                    if isinstance(item, (ast.FunctionDef, ast.AsyncFunctionDef)) and item.name.startswith("test"):
                        yield f"{path}::{name}.{item.name}"


def unit_pathspecs(args):
    """Git applies the same inclusion and exclusion patterns for both reports."""
    if args[:4] == ["git", "ls-files", "-z", "--"] and "|" in args:
        pipe = args.index("|")
        runner = ["|", "xargs", "-0", "-r", "python", "-m", "unittest"]
        if args[pipe:pipe + len(runner)] == runner:
            return args[4:pipe]
    return []


def unit_selection(line):
    """Read the file selectors without a shell and the cases without an import."""
    args = shlex.split(line, comments=True) if isinstance(line, str) else line
    if args[1:3] == ["-m", "unittest"] and args[0] in ("python", "python3"):
        for arg in args[3:]:
            if arg.endswith(".py"):
                yield arg
        return

    patterns = unit_pathspecs(args)
    if not patterns:
        raise SystemExit(f"Unknown unittest selector: {line}")
    cases = list(unit_cases(patterns))
    if not cases:
        raise SystemExit(f"No tests for {line}")
    yield from cases


def driver_path(args, directory):
    """Use the literal script operand, independent of its output and fixture arguments."""
    if len(args) < 2 or not re.fullmatch(r"[\w./-]+", args[1]):
        return None
    path = Path(directory) / args[1]
    if args[0] in ("python", "python3") and path.is_relative_to("tests") and path.suffix == ".py":
        return path.as_posix()
    if args[0] == "node" and path.suffix == ".mjs":
        return path.as_posix()
    return None


def rust_manifests(script, directory):
    """Cargo selects the crate by its manifest. A build of the crate runs no tests."""
    for args in fixture_commands(script, r"cargo\s+test\s"):
        for option, value in zip(args, args[1:]):
            if option == "--manifest-path" and re.fullmatch(r"(?:[\w.-]+/)*Cargo\.toml", value):
                yield (Path(directory) / value).as_posix()


def other_suites(sidecar):
    """Collect in the Mac environment after the native Python modules and browser packages exist."""
    commands = list(workflows())
    steps = [(job, script) for job, _, script in commands]
    rows = dict(presets(json.loads(Path("CMakePresets.json").read_text()), steps))
    covered = defaultdict(set)
    roots_seen = set()
    jobs = set()
    for job, directory, script in commands:
        for manifest in rust_manifests(script, directory):
            covered[manifest].add(job)
        for args in direct_commands(script, rf"(?:{PYTHON}|git ls-files|node|npm)\s"):
            if args[1:] == ["tools/ci/caliper_py_tests.py"]:
                jobs.add(job)
            elif args[1:3] == ["-m", "pytest"]:
                args = args[3:]
                roots = [arg for arg in args if Path(arg).is_dir()]
                roots_seen.update(roots)
                roots.extend(arg for arg in args if arg.endswith(".py") and Path(arg).is_file())
                expr = ["-m", args[args.index("-m") + 1]] if "-m" in args else []
                for case in python_cases(roots + expr):
                    covered[case].add(job)
            elif args[1:3] == ["-m", "unittest"] or (args[0] == "git" and "unittest" in args):
                for case in unit_selection(args):
                    covered[case].add(job)
            elif driver := driver_path(args, directory):
                covered[driver].add(job)
            elif args == ["npm", "test"]:
                for path in node_files(Path(directory)):
                    covered[path].add(job)
    # Collect the shared selection once, and credit only jobs that call its script.
    for paths, marker, _ in SELECTIONS:
        roots_seen.update(paths)
        for case in python_cases([*paths, "-m", marker]):
            covered[case].update(jobs)
    for root, name in sidecar.items():
        for case in python_cases([root]):
            covered[case].add(f"Build / {COLLECTOR} ({name})")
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


def registrations(listing):
    """Keep CTest names and labels. Commands and backtraces contain machine paths."""
    tests = {}
    for test in listing["tests"]:
        name = test["name"]
        props = {p["name"]: p["value"] for p in test.get("properties", [])}
        if props.get("DISABLED"):
            raise ValueError(f"Disabled test: {name}")
        if name in tests:
            raise ValueError(f"Duplicate CTest entry: {name}")
        tests[name] = sorted(props.get("LABELS", []))
    if not tests:
        raise ValueError("Empty CTest inventory")
    return tests


def executable_tests(listing, build):
    """Map a binary to its registrations, including drivers that take it as an argument."""
    executables = defaultdict(list)
    for test in listing["tests"]:
        for arg in test.get("command", []):
            binary = Path(arg)
            if binary.is_relative_to(build) and binary.suffix.lower() in ("", ".exe"):
                executables[binary.stem].append(test["name"])
    return executables


def compilation_units(build):
    """Ninja includes the CMake target in each object path."""
    for unit in json.loads((build / "compile_commands.json").read_text()):
        target = re.search(r"CMakeFiles/([^/]+)\.dir/", unit["command"].replace("\\", "/"))
        path = Path(unit["file"])
        if target and path.is_relative_to(Path.cwd()):
            yield path.relative_to(Path.cwd()).as_posix(), target[1]


def ctest_filters(steps, profile):
    """Map CTest selection arguments to the workflow jobs that use them."""
    filters = defaultdict(set)
    for job, script in steps:
        if job.split(" / ")[-1] != profile:
            continue
        for args in cmake_commands(script):
            if args[0] == "ctest":
                flags = [token for i, arg in enumerate(args) if arg in ("--preset", "-R", "-E", "-L", "-LE")
                         for token in args[i:i + 2]]
                filters[shlex.join(flags)].add(job)
    return filters


def inventory(build, profile, write, cpu_build=None):
    """Compare one configured tree with the portable list used by the docs job."""
    path = Path("tools/ci") / f"ctest-{profile}.gen.json"
    listing = subprocess.check_output(["ctest", "--test-dir", build, "--show-only=json-v1"])
    listing = json.loads(listing)
    tests = registrations(listing)
    saved = None if write else json.loads(path.read_text())
    if profile == "release":
        # Only the device and model gates depend on labels.
        gates = {"spark", "device", "acceptance"}
        data = {"tests": {name: sorted(gates.intersection(labels)) for name, labels in tests.items()}}
        # The native release lane is the test preset, not an assumption that
        # an unselected registration has a local gate.
        selected = subprocess.check_output(["ctest", "--preset", "release", "--show-only=json-v1"])
        omitted = tests.keys() - registrations(json.loads(selected)).keys()
        if omitted:
            raise SystemExit("Outside the release preset: " + ", ".join(sorted(omitted)))
        # Before a build, CTest omits commands for direct executables that do
        # not exist yet. Their registration names match their target names.
        executables = executable_tests(listing, build.resolve())
        for name in tests:
            executables.setdefault(name, [name])
        native = defaultdict(set)
        sources = set(tracked("*.cpp", "*.mm"))
        # A hosted job covers a source only when the CPU build also registers a test of its target.
        hosted = set(json.loads(Path("tools/ci/ctest-linux.gen.json").read_text())["tests"])
        local = set(compilation_units(build))
        local.difference_update((source, target) for source, target in compilation_units(cpu_build)
                                if hosted.intersection(executables.get(target, ())))
        for source, target in local:
            if source in sources and target in executables:
                native[source].update(executables[target])
        data["native"] = {source: sorted(names) for source, names in native.items()}
    else:
        # The sparse sender checkout lacks the workflows. Docs checks that
        # the saved filters still match the jobs. CTest evaluates each one.
        if write:
            filters = ctest_filters(((job, script) for job, _, script in workflows()), profile)
        else:
            filters = saved["selections"]
        selections = {}
        for flags in filters:
            args = shlex.split(flags)
            directory = [] if "--preset" in args else ["--test-dir", build]
            command = ["ctest", *directory, *args, "--show-only=json-v1"]
            selected = registrations(json.loads(subprocess.check_output(command))) if flags else tests
            selections[flags] = sorted(selected)
        data = {"tests": sorted(tests), "selections": selections}
    if write:
        path.write_text(json.dumps(data, indent=2, sort_keys=True) + "\n")
    else:
        for section, entries in data.items():
            expected = saved[section]
            if isinstance(entries, list):
                changed = sorted(set(entries) ^ set(expected))
            else:
                changed = sorted(k for k in entries.keys() | expected.keys() if entries.get(k) != expected.get(k))
            if changed:
                raise SystemExit(f"{path}: stale {section}: {', '.join(changed)}")
    print(f"{path}: {len(tests)} CTest entries")


def record(build):
    job = os.environ["GITHUB_JOB"]
    temp = Path(os.environ["RUNNER_TEMP"])
    listing = subprocess.check_output(["ctest", "--test-dir", build, "--show-only=json-v1"])
    build = build.resolve()
    listing = json.loads(listing)
    registered = registrations(listing)
    scripts = defaultdict(list)
    sidecar = {}
    trees = {build: executable_tests(listing, build)}
    for test in listing["tests"]:
        name = test["name"]
        for arg in test.get("command", []):
            if not arg.endswith((".py", ".cmake", "/tests", "\\tests")):
                continue
            path = Path(arg).resolve()
            if path.is_relative_to(Path.cwd()):
                if path.is_file():
                    scripts[path.relative_to(Path.cwd()).as_posix()].append(name)
                elif path.is_dir() and "pytest" in test["command"]:
                    sidecar[path.relative_to(Path.cwd()).as_posix()] = name
    results = read_results(temp / "ctest-junit")
    # The build of the examples against the installed SDK has a tree and a CTest listing for each project.
    for project in (temp / "instruments/build").resolve().glob("*"):
        results.update(read_results(project))
        listing = subprocess.check_output(["ctest", "--test-dir", project, "--show-only=json-v1"])
        trees[project] = executable_tests(json.loads(listing), project)
    if not registered or not any(state == "passed" for state, _ in results.values()):
        raise SystemExit(f"No CTest inventory or results from {job}")
    native = defaultdict(list)
    for tree, executables in trees.items():
        for source, target in compilation_units(tree):
            if target in executables:
                native[source].extend(executables[target])
    for name, (state, reason) in results.items():
        if state == "not run" and not re.search(r"GPU|Metal|MPS|Vulkan|renderer", reason, re.I):
            raise SystemExit(f"{name} skipped without a hardware reason: {reason}")
    data = dict(tests=registered, scripts=scripts, native=native, results={n: r[0] for n, r in results.items()})
    if job == COLLECTOR:
        data["suites"] = other_suites(sidecar)
    (temp / f"{job}.json").write_text(json.dumps(data))


def recorded_rows(job, data):
    """Only results and explicit local gates give a registration a check."""
    platform = JOBS[job]
    rows = defaultdict(set)
    for name, labels in data["tests"].items():
        checks = rows[name]
        if "acceptance" in labels and platform == "macos":
            checks.add("Local real model (Mac)")
        if {"device", "spark"}.intersection(labels) and platform == "linux":
            checks.add("DGX Spark")
        if "packaged" in labels:
            checks.add("Packaged Mac")
    for name, status in data["results"].items():
        if status == "passed":
            rows[name].add(f"Build / {job}")
        elif status == "not run":
            rows[name].add(f"Local GPU ({platform})")
    for name, checks in data.get("suites", {}).items():
        rows[name].update(checks)
    return rows


def add_script_checks(rows, scripts):
    """CTest names the drivers in the inventory, including those outside the workflow commands."""
    for script, names in scripts.items():
        for name in names:
            rows[script].update(rows[name])


def report(folder):
    from tools.docs import bound_tables
    from tools.docs.readers import reach

    rows = defaultdict(set)
    # A truncated collector file cannot erase a declared preset.
    for name, _ in presets(json.loads(Path("CMakePresets.json").read_text()), []):
        rows[name]
    scripts = defaultdict(set)
    sources = defaultdict(set)
    absent = [job for job in JOBS if not (folder / f"{job}.json").is_file()]
    if absent:
        raise SystemExit(f"No inventory from {', '.join(absent)}. A failed upload does not fail its job. Run that job again.")
    for job, platform in JOBS.items():
        data = json.loads((folder / f"{job}.json").read_text())
        for script, names in data["scripts"].items():
            scripts[script].update(names)
        for name, checks in recorded_rows(job, data).items():
            rows[name].update(checks)
        for path, names in data["native"].items():
            # A suite can compile different sources on each platform. A Mac
            # pass for a mixed suite cannot cover its Windows source files.
            for test in names:
                for gate in rows[test]:
                    if f" / {job}" in gate or f"({platform})" in gate:
                        sources[path].add(gate)
    add_script_checks(rows, scripts)

    # The hosted builds omit sources that need the local CUDA toolkit.
    # A local selection never substitutes for a hosted result of the same entry.
    release = json.loads(Path("tools/ci/ctest-release.gen.json").read_text())
    for name, labels in release["tests"].items():
        if name not in rows or {"spark", "device", "acceptance"}.intersection(labels):
            rows[name].update(reach.release_gates(labels))
    for path, names in release["native"].items():
        for name in names:
            sources[path].update(reach.release_gates(release["tests"][name]))
    # A file outside every discovery root must fail too.
    for path in tracked("*.cpp", "*.mm"):
        if not re.search(r"^\s*(?:DOCTEST_)?TEST_CASE(?:_FIXTURE|_TEMPLATE)?\(", Path(path).read_text(), re.M):
            continue
        checks = rows[path]
        checks.update(sources[path])
        # External SDK probes build under the CTest driver of their install project.
        for parent in Path(path).parents:
            driver = (parent / "run.cmake").as_posix()
            if driver in scripts:
                checks.update(rows[driver])
                break
    listed = {name.partition(":")[0] for name in rows}
    for path in tracked("test_*.py", "*/test_*.py", "*_test.py", "*/acceptance_*.py", "*/e2e.py",
                        "*.spec.ts", "*.node.ts", "web/wasm/test/*.mjs"):
        if path not in listed:
            rows[path]
    for case in unit_cases(["tests/commands/tools/test_*.py"]):
        rows[case].update(rows.get(case.partition("::")[0], ()))
    # The Rust job runs the whole crate. Only tracked sources belong to its test inventory.
    for manifest in tracked("*/Cargo.toml"):
        for source in tracked(f"{Path(manifest).parent}/*.rs"):
            text = Path(source).read_text()
            if "#[test]" not in text:
                continue
            rows[manifest]
            for name in re.findall(r"#\[test\]\s+fn\s+(\w+)", text):
                rows[f"{source}::{name}"].update(rows[manifest])
    print("## Reach of Checks\n")
    print(bound_tables.render(reach.table("Preset or Test", rows, sorted(folder.glob("*.json")))), end="")
    missing = [name for name in rows if not rows[name]]
    if missing:
        raise SystemExit("No check reaches:\n" + "\n".join(sorted(missing)))


if __name__ == "__main__":
    import argparse

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["record", "report", "inventory", "table"])
    parser.add_argument("--profile", choices=["release", "linux", "sender"])
    parser.add_argument("--write", action="store_true")
    parser.add_argument("--cpu-build", type=Path, help="Linux CPU tree for the local release comparison")
    parser.add_argument("--inventories", type=Path, help="Add recorded job inventories to the system table")
    parser.add_argument("folder", type=Path)
    args = parser.parse_args()
    if args.action == "table":
        from tools.ci.checks_table import write

        write(Path("."), args.folder, args.inventories)
    elif args.action == "inventory":
        if not args.profile:
            parser.error("inventory requires --profile")
        if args.profile == "release" and not args.cpu_build:
            parser.error("the local release inventory needs --cpu-build")
        inventory(args.folder, args.profile, args.write, args.cpu_build)
    else:
        (record if args.action == "record" else report)(args.folder)

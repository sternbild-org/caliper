"""Show the reach of declared checks by system, with optional results from one Build run."""

import csv
import json
import re
import shlex
from collections import defaultdict
from itertools import product
from pathlib import Path

from tools.ci import check_reach, workflow_jobs
from tools.docs import bound_tables
from tools.docs.readers import Table, reach

SYSTEMS = ("macOS", "Linux", "Windows", "browser")


def matrix_rows(job):
    """Keep each runner and its other matrix values together for step conditions."""
    matrix = job.get("strategy", {}).get("matrix", {})
    axes = {k: v for k, v in matrix.items() if k not in ("include", "exclude")}
    if axes or not matrix:
        for items in product(*axes.values()):
            row = dict(zip(axes, items, strict=True))
            if not any(excluded.items() <= row.items() for excluded in matrix.get("exclude", [])):
                yield row
    # An include list from a previous job has no declared runner values.
    if isinstance(matrix.get("include"), list):
        yield from matrix["include"]


def runners(job):
    """Resolve literal matrix references in the runner and the job environment."""
    reference = re.compile(r"\$\{\{\s*matrix\.(\w+)\s*}}")
    for row in matrix_rows(job):
        runner = job.get("runs-on", "")
        if isinstance(runner, str) and (match := reference.fullmatch(runner)):
            runner = row.get(match[1], "")
        labels = runner if isinstance(runner, list) else [runner]
        fields = {f"matrix.{key}": value for key, value in row.items()}
        for key, value in job.get("env", {}).items():
            if (match := reference.fullmatch(value)) and match[1] in row:
                fields[f"env.{key}"] = row[match[1]]
        for prefix, system in (("macos", "macOS"), ("ubuntu", "Linux"), ("linux", "Linux"), ("windows", "Windows")):
            if any(label.lower().startswith(prefix) for label in labels):
                yield system, {**fields, "runner.os": system}


def declared_suites(config, steps):
    """Keep the collector's suite names even before a hosted run lists individual cases."""
    folders = {Path(preset["binaryDir"].removeprefix("${sourceDir}/"))
               for preset in config.get("configurePresets", []) if "binaryDir" in preset}
    for source, step in steps:
        command = workflow_jobs.command(step)
        for manifest in check_reach.rust_manifests(command, step.get("working-directory", ".")):
            yield manifest, source
        for workspace, args in check_reach.browser_selections(command, step.get("working-directory")):
            if workspace != "web":
                continue
            for arg in args:
                if project := re.fullmatch(r"--project=([\w.-]+)", arg):
                    yield check_reach.WEB_PROJECT + project[1], source
        # Browser steps can also run native tests directly from preset build folders.
        for args in check_reach.fixture_commands(command, r"[\w./-]+/caliper_\w+(?:\s|$)"):
            binary = Path(args[0])
            # A case filter cannot establish a selection of the whole executable.
            if binary.parent in folders and not any(arg.startswith("-") for arg in args[1:]):
                yield binary.name, source


def named_ctests(command):
    """Keep exact names from direct CTest selections. Leave patterns to the inventories."""
    for args in check_reach.cmake_commands(command):
        if args[0] != "ctest":
            continue
        if "|" in args:
            args = args[:args.index("|")]
        if "-R" not in args or "-E" in args:
            continue
        selector = args[args.index("-R") + 1]
        if match := re.fullmatch(r"\^(?:([\w-]+)|\(([\w-]+(?:\|[\w-]+)*)\))\$", selector):
            yield from (match[1] or match[2]).split("|")


def direct_checks(command, directory, named):
    """Keep literal file selections even when a workflow step groups several invocations."""
    invocation = rf"(?:{check_reach.PYTHON}|node|npm|sternbild-docs|mkdocs|check_cases)\s"
    tools = []
    for args in check_reach.direct_commands(command, invocation):
        # The summary rejects incomplete CTest results. The runner can compute
        # the directory argument, but the workflow gives the script path directly.
        if args[0] in ("python", "python3") and args[1:2] == ["tools/ci/ctest_summary.py"]:
            yield args[1]
            continue
        if any(re.search(r"[;&|<>`]|\$\(", arg) for arg in args):
            continue
        if args[0] == "check_cases":
            # A doctest filter selects part of a binary. Credit only that selection.
            if len(args) == 3 and re.fullmatch(r"--test-case=[^$]+", args[2]):
                target = Path(args[1]).name
                if re.fullmatch(r"[\w.-]+", target):
                    yield shlex.join([target, args[2]])
        elif driver := check_reach.driver_path(args, directory):
            yield driver
        elif args[1:3] in (["-m", "unittest"], ["-m", "pytest"]):
            for arg in args[3:]:
                if not arg.startswith("-") and re.fullmatch(r"[\w./-]+\.py", arg):
                    yield (directory / arg).as_posix()
        elif args[1:3] == ["tools/ci/check_reach.py", "inventory"]:
            # A write refreshes the list. Only a comparison checks the saved profile.
            if "--write" not in args:
                for flag, profile in zip(args, args[1:]):
                    if flag == "--profile" and re.fullmatch(r"[\w-]+", profile):
                        yield " ".join([*args[1:3], flag, profile])
        elif args[0] in ("mkdocs", "sternbild-docs") or args in (["npm", "test"], ["npm", "run", "typecheck"]):
            tools.append(" ".join(args))
        elif len(args) > 1 and re.fullmatch(r"[\w./-]+\.py", args[1]) and "record" not in args:
            flags = [arg for arg in args if arg.startswith("--check")]
            # The sanitizer suites run their result check after CTest in the same step.
            if "--ctest-exit-code" in args:
                yield args[1]
            elif Path(args[1]).name.startswith(("check_", "smoke_")) or flags:
                tools.append(" ".join([args[1], *flags]))
    # A step name can identify one tool, but a group needs a row for each check.
    if not named or len(tools) > 1:
        yield from tools


def step_checks(step):
    """Use declared suite, action and step names, then direct invocations."""
    if "suites" in step.get("with", {}):
        yield from step["with"]["suites"].split()
        return
    if "run" not in step:
        return
    checks = list(run_checks(step))
    yield from checks
    # An action can name an otherwise anonymous check. Setup actions also mention test tools.
    action = step.get("action")
    if action and not checks and "name" not in step and re.search(
            r"(?:^|\band )(?:check|test|verify|validate)\b", action.get("description", ""), re.I):
        yield action["name"]


def run_checks(step):
    command = workflow_jobs.command(step)
    # A browser comparison can run native CTest fixtures before the browser cases.
    if "-R" in command:
        yield from named_ctests(command)
    # The table needs the selected file names. Only the Build collector reads individual cases.
    for args in check_reach.direct_commands(command, r"git\s+(?:ls-files|diff)\s"):
        if patterns := check_reach.unit_pathspecs(args):
            yield from check_reach.tracked(*patterns)
        elif args[:2] == ["git", "diff"] and "|" in args:
            # The import check passes the added files to Ruff through xargs.
            match args[args.index("|") + 1:]:
                case ["xargs", "-0", "-r", "ruff", "check", "--select", rules, "--"]:
                    yield f"ruff check --select {rules}"
    for workspace, args in check_reach.browser_selections(command, step.get("working-directory")):
        for arg in args:
            if not arg.startswith("-") and re.fullmatch(r"[\w./-]+\.spec\.ts", arg):
                yield (Path(workspace) / arg).as_posix()
            elif arg.startswith("--reporter="):
                # Playwright loads the result check from the package or the checkout root.
                for reporter in arg.removeprefix("--reporter=").split(","):
                    if reporter.startswith("$GITHUB_WORKSPACE/"):
                        reporter = reporter.removeprefix("$GITHUB_WORKSPACE/")
                    else:
                        reporter = (Path(workspace) / reporter).as_posix()
                    if re.fullmatch(r"[\w./-]+\.mjs", reporter):
                        yield f"Playwright reporter {reporter}"
    name = step.get("name")
    yield from direct_checks(command, Path(step.get("working-directory", ".")), name)
    if name:
        # Leave setup, cache transfer and result summaries out of the check list.
        if re.match(r"^(Install|Make|Warn|Fetch|Restore|Save|Require|Configure|Stage|Upload|Publish|Create|"
                    r"Record|Write|Decide|Package)\b", name):
            return
        if name.startswith("Build ") and not re.search(r"\btests?\b", name, re.I):
            return
        if not re.search(r"\b(summary|reports|metrics|Dependencies|Directories|Fixtures and Module|Runner Python|Build)$", name):
            yield name


def browser_check(name):
    """Browser cases use the same column on all runners."""
    if name.startswith((check_reach.WEB_PROJECT, "web/test/", "sdk/js/tests/", "web/wasm/test/")):
        return ".node.ts" not in name
    return bool(re.search(r"\b(browser|playwright|swiftshader|canvas 2d)\b", name, re.I))


def browser_drivers(step):
    """A Node driver can select a browser independently of the job's runner."""
    if "--browser" not in step.get("run", ""):
        return
    directory = Path(step.get("working-directory", "."))
    for args in check_reach.direct_commands(workflow_jobs.command(step), r"node\s"):
        if "--browser" in args[2:] and (driver := check_reach.driver_path(args, directory)):
            yield driver
            if "name" in step:
                yield step["name"]


def selections(jobs, rows):
    """Use runner conditions before the reach tool follows preset inheritance."""
    platforms = {}
    commands = []
    for path, _, job, spec, steps in jobs:
        if spec.get("if") == "false":
            continue
        hosts = list(runners(spec))
        platforms[job] = {system for system, _ in hosts}
        for step in steps:
            conditions = tuple(workflow_jobs.step_conditions(path, step))
            systems = {system for system, fields in hosts
                       if all(workflow_jobs.permits(condition, fields) for _, condition in conditions)}
            browser_names = set(browser_drivers(step))
            for name in step_checks(step):
                browser = name in browser_names or browser_check(name) or step.get("working-directory") == "web/wasm/test"
                for system in systems:
                    rows[name]["browser" if browser else system].add(job)
            if "run" in step:
                commands.extend(((job, system), step) for system in systems)
    return platforms, commands


def recorded_systems(name, check, job, platforms):
    if browser_check(name):
        return {"browser"}
    if " / " in check:
        return platforms[check.partition(" (")[0]]
    if check.startswith("Local GPU"):
        return platforms[f"Build / {job}"]
    if "Mac" in check:
        return {"macOS"}
    if "Linux" in check or "DGX Spark" in check or "CUDA devices" in check:
        return {"Linux"}
    raise ValueError(f"Unknown local gate: {check}")


def system_table(root, jobs, sources, inventories=None):
    rows = defaultdict(lambda: defaultdict(set))
    platforms, steps = selections(jobs, rows)
    preset_file = Path("CMakePresets.json")
    sources.add(preset_file)
    config = json.loads((root / preset_file).read_text())
    for name, (job, system) in declared_suites(config, steps):
        rows[name]["browser" if name.startswith(check_reach.WEB_PROJECT) else system].add(job)
    commands = [(source, workflow_jobs.command(step)) for source, step in steps]
    presets = dict(check_reach.presets(config, commands))
    for name, selected in presets.items():
        cells = rows[name]
        for job, system in selected:
            cells[system].add(job)
    # All three portable lists come from Linux. A local release selection says
    # nothing about registration in a hosted Mac or Windows tree.
    linux = [(job, command) for (job, system), command in commands if system == "Linux"]
    for name, checks in reach.ctest_rows(root, linux, sources).items():
        rows[name]["Linux"].update(checks)

    if inventories is not None:
        files = {job: inventories / f"{job}.json" for job in check_reach.JOBS}
        if not any(path.is_file() for path in files.values()):
            raise ValueError(f"No Build inventories in {inventories}")
        for job, path in files.items():
            if path.is_file():
                sources.add(path)
                data = json.loads(path.read_text(encoding="utf-8"))
                recorded = check_reach.recorded_rows(job, data)
                # The same CTest name can use different drivers on different systems.
                check_reach.add_script_checks(recorded, data.get("scripts", {}))
                for name, checks in recorded.items():
                    # The collector repeats preset job names without the step's runner conditions.
                    if name in presets:
                        continue
                    cells = rows[name]
                    for check in checks:
                        # The collector names the job, but only the workflow knows its step's system.
                        if any(check in selected for selected in cells.values()):
                            continue
                        for system in recorded_systems(name, check, job, platforms):
                            cells[system].add(check)

    return Table(("Check", *SYSTEMS), [
        (name, *(", ".join(sorted(cells[system])) for system in SYSTEMS))
        for name, cells in sorted(rows.items())
    ], sorted(sources), code={"Check"})


def gaps(table, jobs, root=Path(".")):
    """List each partial row once. Only an explicit system condition supplies a quote."""
    conditions = defaultdict(set)
    commands = []
    for path, _, _, _, steps in jobs:
        for step in steps:
            for source, condition in workflow_jobs.step_conditions(path, step):
                if "runner.os" not in condition and "matrix.os" not in condition:
                    continue
                quote = f"{source}  if: {condition}"
                for name in step_checks(step):
                    conditions[name].add(quote)
                if "run" in step:
                    commands.append((quote, step))
    if commands:
        config = json.loads((root / "CMakePresets.json").read_text())
        for name, quote in declared_suites(config, commands):
            conditions[name].add(quote)
        scripts = [(quote, workflow_jobs.command(step)) for quote, step in commands]
        for name, quotes in check_reach.presets(config, scripts):
            conditions[name].update(quotes)

    yield (*table.columns, "Missing Systems", "Condition")
    for name, *cells in table.rows:
        if any(cells) and not all(cells):
            missing = [system for system, cell in zip(SYSTEMS, cells, strict=True) if not cell]
            yield (name, *cells, ", ".join(missing), " | ".join(sorted(conditions[name])))


def write(root, folder, inventories=None):
    sources = set()
    jobs = list(workflow_jobs.declarations(root, sources))
    table = system_table(root, jobs, sources, inventories)
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "checks.md").write_text(
        "# Checks by System\n\n"
        "Each cell lists the jobs or local gates that select the check. A selection does not prove a pass. "
        "An empty cell means that the declarations and supplied inventories show no selection for that system.\n\n"
        "The saved CTest inventories cover Linux. Browser checks use the browser column on all runners.\n\n"
        + bound_tables.render(table), encoding="utf-8")
    for filename, lines in (("stages.tsv", workflow_jobs.stages(jobs)), ("gaps.tsv", gaps(table, jobs, root))):
        with (folder / filename).open("w", encoding="utf-8", newline="") as output:
            csv.writer(output, delimiter="\t", lineterminator="\n").writerows(lines)

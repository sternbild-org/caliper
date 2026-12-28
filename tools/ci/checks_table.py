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


def direct_arguments(step):
    """Accept one direct invocation. A shell script can contain examples and nested commands."""
    command = workflow_jobs.command(step).strip()
    if not command.startswith(("python ", "python3 ", '"$CALIPER_PYTHON" ', "node ", "npx playwright test ",
                               "sternbild-docs ", "mkdocs ")):
        return []
    if "\n" in command:
        return []
    args = shlex.split(command, comments=True)
    if any(re.search(r"[;&|<>`]|\$\(", arg) for arg in args):
        return []
    return args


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
    for args in check_reach.direct_commands(command, r"git\s+ls-files\s"):
        if patterns := check_reach.unit_pathspecs(args):
            yield from check_reach.tracked(*patterns)
    # Several suites can select the same file with different projects or tags.
    args = direct_arguments(step)
    directory = Path(step.get("working-directory", "."))
    driver = check_reach.driver_path(args, directory)
    if driver:
        yield driver
    elif args[:3] == ["npx", "playwright", "test"] or args[1:3] in (["-m", "unittest"], ["-m", "pytest"]):
        suffix = ".spec.ts" if args[0] == "npx" else ".py"
        for arg in args[3:]:
            if arg.endswith(suffix) and not arg.startswith("-"):
                yield (directory / arg).as_posix()
    name = step.get("name")
    if name:
        # Leave setup, cache transfer and result summaries out of the check list.
        if re.match(r"^(Install|Make|Warn|Fetch|Restore|Save|Require|Configure|Stage|Upload|Publish|Create|"
                    r"Record|Write|Decide|Package)\b", name):
            return
        if name.startswith("Build ") and not re.search(r"\btests?\b", name, re.I):
            return
        if not re.search(r"\b(summary|reports|metrics|Dependencies|Directories|Fixtures and Module|Runner Python|Build)$", name):
            yield name
        return
    if driver or not args:
        return
    if args[0] in ("mkdocs", "sternbild-docs"):
        yield " ".join(args)
    elif len(args) > 1 and "record" not in args:
        flags = [arg for arg in args if arg.startswith("--check")]
        if Path(args[1]).name.startswith(("check_", "smoke_")) or flags:
            yield " ".join([args[1], *flags])


def browser_check(name):
    """Browser cases use the same column on all runners."""
    if name.startswith(("web Playwright project ", "web/test/", "sdk/js/tests/", "web/wasm/test/")):
        return ".node.ts" not in name
    return bool(re.search(r"\b(browser|playwright|swiftshader|canvas 2d)\b", name, re.I))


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
            for name in step_checks(step):
                browser = browser_check(name) or step.get("working-directory") == "web/wasm/test"
                for system in systems:
                    rows[name]["browser" if browser else system].add(job)
            if "run" in step:
                commands.append((job, systems, workflow_jobs.command(step)))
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
    platforms, commands = selections(jobs, rows)
    config = Path("CMakePresets.json")
    sources.add(config)
    steps = [((job, system), command) for job, systems, command in commands for system in systems]
    presets = dict(check_reach.presets(json.loads((root / config).read_text()), steps))
    for name, selected in presets.items():
        cells = rows[name]
        for job, system in selected:
            cells[system].add(job)
    # All three portable lists come from Linux. A local release selection says
    # nothing about registration in a hosted Mac or Windows tree.
    linux = [(job, command) for job, systems, command in commands if "Linux" in systems]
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
                for name, checks in check_reach.recorded_rows(job, data).items():
                    # The collector repeats preset job names without the step's runner conditions.
                    if name in presets:
                        continue
                    cells = rows[name]
                    for check in checks:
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
                if "--preset" in step.get("run", ""):
                    commands.append((quote, workflow_jobs.command(step)))
    if commands:
        config = json.loads((root / "CMakePresets.json").read_text())
        for name, quotes in check_reach.presets(config, commands):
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

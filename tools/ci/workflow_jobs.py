"""Read workflow jobs, composite steps and the events that can start each job."""

import re
from fnmatch import fnmatchcase
from pathlib import Path

import yaml


def step_conditions(path, step):
    """Each composite step needs its own condition and those of its callers."""
    yield from step.get("caller_conditions", ())
    if condition := step.get("if"):
        yield step.get("source", path), condition


def declarations(root, sources=None):
    """Keep the YAML key 'on' and conditions as text, including in local actions."""
    def load(path):
        if sources is not None:
            sources.add(path.relative_to(root))
        return yaml.load(path.read_text(encoding="utf-8"), Loader=yaml.BaseLoader)

    def expand(steps, path, callers=()):
        for step in steps:
            if step.get("if") == "false":
                continue
            step = {**step, "source": path, "caller_conditions": callers}
            yield step
            action = step.get("uses", "")
            if not action.startswith("./.github/actions/"):
                continue
            source = Path(action) / "action.yml"
            declaration = load(root / source)
            children = declaration["runs"]["steps"]
            # Only the single step can take the action name. Keep its own source and condition.
            if len(children) == 1 and "suites" not in step.get("with", {}):
                children = [{**children[0], "action": declaration}]
            yield from expand(children, source, tuple(step_conditions(path, step)))

    for path in sorted((root / ".github/workflows").glob("*.y*ml")):
        data = load(path)
        source = path.relative_to(root)
        for name, job in data["jobs"].items():
            yield (source, data.get("on", {}), f'{data["name"]} / {name}',
                   job, list(expand(job.get("steps", []), source)))


def command(step):
    """Treat a continued command as one workflow declaration."""
    return step["run"].replace("\\\n", " ")


def main_push(filters):
    """A tag-only push does not select the main branch."""
    if not isinstance(filters, dict):
        return True
    if "branches" in filters:
        selected = False
        for pattern in filters["branches"]:
            if fnmatchcase("main", pattern.removeprefix("!")):
                selected = not pattern.startswith("!")
        return selected
    if "branches-ignore" in filters:
        return not any(fnmatchcase("main", pattern) for pattern in filters["branches-ignore"])
    return not {"tags", "tags-ignore"}.intersection(filters)


def permits(condition, fields):
    """Apply literal comparisons in the workflow. Other conditions still depend on the run."""
    if condition == "false":
        return False
    comparison = r"""\b([\w.-]+)\s*([!=]=)\s*['"]([^'"]*)['"]"""
    return any(all((fields[field] == target) == (operator == "==")
                   for field, operator, target in re.findall(comparison, clause) if field in fields)
               for clause in condition.split("||"))


def output_conditions(jobs):
    """Trace a job output only when it forwards a step output unchanged."""
    guards = {}
    for path, _, name, job, _ in jobs:
        job_id = name.rpartition(" / ")[-1]
        steps = {step["id"]: step for step in job.get("steps", []) if "id" in step}
        for key, value in job.get("outputs", {}).items():
            match = re.fullmatch(r"\$\{\{\s*steps\.([\w-]+)\.outputs\.[\w-]+\s*}}", value)
            if match and match[1] in steps:
                field = f"needs.{job_id}.outputs.{key}"
                guards.setdefault(path, {})[field] = (job.get("if", ""), steps[match[1]].get("if", ""))
    return guards


def stages(jobs):
    """A reusable workflow receives the event of the job that calls it."""
    jobs = list(jobs)
    guards = output_conditions(jobs)

    def allows(path, condition, event):
        fields = {"github.event_name": "push" if event.startswith("tags ") else event}
        # A skipped step supplies an empty output. A step that can run still has an unknown result.
        absent = {field: "" for field, conditions in guards.get(path, {}).items()
                  if not all(permits(test, fields) for test in conditions)}
        return permits(condition, fields | absent)

    calls = {}
    records = []
    for path, triggers, name, job, _ in jobs:
        if isinstance(triggers, str):
            triggers = [triggers]
        if not isinstance(triggers, dict):
            triggers = dict.fromkeys(triggers)
        condition = job.get("if", "")
        events = {event for event in triggers if event == "workflow_call" or allows(path, condition, event)}
        if "push" in events:
            filters = triggers["push"]
            if isinstance(filters, dict) and "tags" in filters:
                events.add("tags " + ", ".join(filters["tags"]))
            if not main_push(filters):
                events.remove("push")
        if "uses" in job:
            calls.setdefault(Path(job["uses"]), set()).update(events)
        records.append((path, name, events, condition))

    columns = ("pull_request", "merge_group", "push", "workflow_dispatch")
    yield ("Workflow File", "Job", "Pull Request", "Merge Group", "Push to Main", "Manual", "Other", "Job Condition")
    for path, name, events, condition in records:
        if "workflow_call" in events:
            events.update(event for event in calls.get(path, ()) if allows(path, condition, event))
        yield (path.as_posix(), name, *("yes" if event in events else "" for event in columns),
               ", ".join(sorted(events.difference(columns))), " ".join(condition.splitlines()))

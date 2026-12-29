#!/usr/bin/env python3
"""Find the merge group that checked a push and its cache artifacts.

The hosted GitHub CLI reads Actions with GH_TOKEN. An incomplete lookup
cannot exempt a push from the full run.
"""
import json
import os
import subprocess
from collections import defaultdict

# The ten checks that the merge queue requires, by workflow (CI, Workflow Selection and Merging).
REQUIRED = {
    ".github/workflows/build.yml": ("macos", "windows", "linux"),
    ".github/workflows/sanitizers.yml": ("asan", "tsan"),
    ".github/workflows/identity.yml": ("identity",),
    ".github/workflows/boundaries.yml": ("boundaries",),
    ".github/workflows/layout.yml": ("layout",),
    ".github/workflows/web.yml": ("views",),
    ".github/workflows/docs.yml": ("docs",),
}
# A change of only docs and the site skips these three jobs and the Mac builds.
SCOPED = ("windows", "linux", "views")
# The GitHub CLI can fail to run or return incomplete or invalid data.
REQUEST_ERRORS = (OSError, subprocess.CalledProcessError, ValueError, KeyError, TypeError)


def records(endpoint, field):
    # GitHub CLI, gh api. Follow every Link header and keep the JSON pages separate.
    pages = subprocess.check_output(
        ["gh", "api", "--paginate", "--slurp", f"repos/{{owner}}/{{repo}}/actions/{endpoint}"], text=True
    )
    return [row for page in json.loads(pages) for row in page[field]]


def merge_groups(runs, sha):
    """Split the runs of a commit by merge group. Results of different groups never combine."""
    groups = defaultdict(list)
    for run in runs:
        # GitHub Actions REST, List workflow runs. A pull request can name the same commit.
        if run["event"] == "merge_group" and run["head_sha"] == sha:
            # GitHub merge_group uses one temporary branch for each group.
            groups[run["head_branch"]].append(run)
    return groups.values()


def required_passed(group):
    """Read the jobs and not the result of a run. Optional jobs such as reach and wheel can fail or still run."""
    results = defaultdict(set)
    for run in group:
        if run["path"] in REQUIRED:
            # GitHub Actions REST, List jobs for a workflow run. The default is the latest attempt of each job.
            for job in records(f'runs/{run["id"]}/jobs', "jobs"):
                # A set keeps each result. A second run of a workflow cannot hide the failure of the first.
                results[run["path"], job["name"]].add(job["conclusion"])
    # The macos check accepts a skipped Mac build only after an explicit docs-only result of the scope job.
    # Thus a skipped job counts only if the Mac build of the same group skipped too.
    scoped = results[".github/workflows/build.yml", "macos-release"]
    if scoped not in ({"success"}, {"skipped"}):
        return False
    return all(results[workflow, name] == (scoped if name in SCOPED else {"success"})
               for workflow, names in REQUIRED.items() for name in names)


def lookup(sha):
    try:
        # GitHub Actions REST, List workflow runs for a repository. Filter by event and full commit ID.
        runs = records(f"runs?event=merge_group&head_sha={sha}", "workflow_runs")
        return next((group for group in merge_groups(runs, sha) if required_passed(group)), [])
    except REQUEST_ERRORS:
        # Without evidence of a passed group, the push must run every selected job.
        print("::warning::Could not verify the merge group. Run all checks for this push.")
        return []


# The cache version includes the archive format. Match each producer image in Build and Boundaries.
RUNNERS = {"macOS-ARM64": "macos-15", "Windows-X64": "windows-latest",
           "Linux-ARM64": "ubuntu-24.04-arm", "Linux-X64": "ubuntu-latest"}


def archives(group):
    """List only handoffs from this group, once per immutable cache key."""
    by_key = {}
    for run in group:
        # Optional jobs such as reach and wheel can end after the required checks. gh run watch waits for the end.
        if run["status"] != "completed":
            subprocess.run(["gh", "run", "watch", str(run["id"])], check=True, stdout=subprocess.DEVNULL)
        for artifact in records(f'runs/{run["id"]}/artifacts', "artifacts"):
            # The save-cache action names its artifacts separately from reports and release assets.
            if not artifact["name"].startswith("queue-cache-"):
                continue
            # Each run can have several attempts. Prefer the last producer of the same immutable key.
            # The first three separators end the platform, attempt and producer. The key can contain underscores.
            platform, attempt, owner, key = artifact["name"].removeprefix("queue-cache-").split("_", 3)
            if key not in by_key or int(attempt) > by_key[key]["attempt"]:
                by_key[key] = dict(runner=RUNNERS[platform], attempt=int(attempt), owner=owner, key=key,
                                   run=run["id"], artifact=artifact["id"])
    return list(by_key.values())


def main():
    group = lookup(os.environ["GITHUB_SHA"])
    with open(os.environ["GITHUB_OUTPUT"], "a") as output:
        print(f"passed={json.dumps(bool(group))}", file=output)
        # Only one workflow on each push publishes the caches of the whole group.
        if os.environ.get("PUBLISH_CACHES") == "true" and group:
            try:
                available = archives(group)
            except REQUEST_ERRORS:
                # The required checks passed. A later run can replace a missing cache.
                print("::warning::Could not list cache archives. Skip the cache transfer.")
                available = []
            print(f"archives={json.dumps(available)}", file=output)


if __name__ == "__main__":
    main()

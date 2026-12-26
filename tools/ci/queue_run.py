#!/usr/bin/env python3
"""Find the merge group that checked a push and its cache artifacts.

The hosted GitHub CLI reads Actions with GH_TOKEN. An incomplete lookup
cannot exempt a push from the full run.
"""
import json
import os
import subprocess
from collections import defaultdict

# CI, Workflow Selection and Merging. Build owns macos/windows/linux and Sanitizers owns asan/tsan.
REQUIRED = {"build", "sanitizers", "identity", "boundaries", "layout"}
# The GitHub CLI can fail to run or return incomplete or invalid data.
REQUEST_ERRORS = (OSError, subprocess.CalledProcessError, ValueError, KeyError, TypeError)


def records(endpoint, field):
    # GitHub CLI, gh api. Follow every Link header and keep the JSON pages separate.
    pages = subprocess.check_output(
        ["gh", "api", "--paginate", "--slurp", f"repos/{{owner}}/{{repo}}/actions/{endpoint}"], text=True
    )
    return [row for page in json.loads(pages) for row in page[field]]


def passed_group(runs, sha):
    """Select a group by its required workflows. Browser views needs a separate job check."""
    groups = defaultdict(list)
    for run in runs:
        # GitHub Actions REST, List workflow runs. A pull request can name the same commit.
        if run["event"] == "merge_group" and run["head_sha"] == sha:
            groups[run["head_branch"]].append(run)

    required = {f".github/workflows/{name}.yml" for name in REQUIRED}
    for group in groups.values():
        # GitHub merge_group uses a temporary branch. Never combine results from different groups.
        passed = {run["path"] for run in group
                  if run["status"] == "completed" and run["conclusion"] == "success"}
        if required <= passed:
            return group
    return []


def views_passed(run):
    # The wheel can fail or still run after views passes. Read the jobs of the latest attempt.
    jobs = records(f'runs/{run["id"]}/jobs', "jobs")
    results = {job["name"]: job["conclusion"] for job in jobs}
    # Actions prefixes a reusable workflow job with the name of its caller.
    scope = results.get("web-scope / scope", results.get("web-scope"))
    return scope == "success" and results.get("views") in ("success", "skipped")


def lookup(sha):
    try:
        # GitHub Actions REST, List workflow runs for a repository. Filter by event and full commit ID.
        runs = records(f"runs?event=merge_group&head_sha={sha}", "workflow_runs")
        group = passed_group(runs, sha)
        if any(views_passed(run) for run in group if run["path"] == ".github/workflows/web.yml"):
            return group
        return []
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
        # Optional jobs such as wheel can finish after the required checks. gh run watch waits for completion.
        if run["status"] != "completed":
            subprocess.run(["gh", "run", "watch", str(run["id"])], check=True, stdout=subprocess.DEVNULL)
        for artifact in records(f'runs/{run["id"]}/artifacts', "artifacts"):
            # The save-cache action names its artifacts separately from reports and release assets.
            if not artifact["name"].startswith("queue-cache-"):
                continue
            # Each run can have several attempts. Prefer the last producer of the same immutable key.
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

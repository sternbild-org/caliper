#!/usr/bin/env python3
"""Delete only compiler archives that a completed save on the default branch replaced."""
import json
import os
import re
from collections import defaultdict
from contextlib import closing
from datetime import datetime
from http.client import HTTPException, HTTPSConnection
from urllib.parse import quote, urlencode

# compiler-cache includes the sccache version because the object format can change.
PREFIX = "sccache-v0.19.0-"
# The hosted images of Build, the sanitizer jobs and the wheel job supply these runner.os and runner.arch pairs.
# The configuration can contain hyphens. Only the final separator precedes the full Git commit ID.
ARCHIVE = re.compile(re.escape(PREFIX) + r"((?:macOS-ARM64|Windows-X64|Linux-ARM64)-[\w-]+)-([0-9a-fA-F]{40})",
                     re.ASCII)
# Build cannot wait for the independent saves of sanitizers.yml and web.yml.
INDEPENDENT = {"macOS-ARM64-asan-all", "macOS-ARM64-tsan-main", "Linux-ARM64-linux-asan",
               "Linux-ARM64-linux-tsan", "macOS-ARM64-wheel"}


def request(method, endpoint, **query):
    """Keep the credential on the GitHub host and omit response text from failures."""
    path = f"/repos/{os.environ['GITHUB_REPOSITORY']}/{endpoint}"
    if query:
        path += "?" + urlencode(query)
    headers = {"Authorization": "Bearer " + os.environ["GH_TOKEN"], "User-Agent": "caliper"}
    try:
        with closing(HTTPSConnection("api.github.com")) as client:
            client.request(method, path, headers=headers)
            with client.getresponse() as response:
                # GitHub REST, Delete a GitHub Actions cache for a repository using a cache ID.
                # A concurrent run can remove the same ID between the list and the delete.
                if method == "DELETE" and response.status in (204, 404):
                    return response.status == 204
                if method != "GET" or response.status != 200:
                    raise SystemExit(f"{method} {endpoint} failed with HTTP {response.status}")
                return json.load(response), 'rel="next"' in response.getheader("Link", "")
    except (HTTPException, OSError, ValueError) as error:
        raise SystemExit(f"{method} {endpoint} failed ({type(error).__name__})") from None


def pages(endpoint, **query):
    # GitHub REST uses numbered pages. Keep the original filters on every page.
    page = 1
    while True:
        data, more = request("GET", endpoint, page=page, **query)
        yield data
        if not more:
            return
        page += 1


def groups(ref):
    """Finish the list before a delete can move an entry to an earlier page."""
    result = defaultdict(dict)
    # Last access can change during the list. Use creation order and count each immutable ID once.
    for page in pages("actions/caches", ref=ref, key=PREFIX, sort="created_at", direction="asc"):
        try:
            for row in page["actions_caches"]:
                match = ARCHIVE.fullmatch(row["key"])
                if row["ref"] != ref or not match:
                    continue
                group, commit = match.groups()
                number, size = row["id"], row["size_in_bytes"]
                created = datetime.fromisoformat(row["created_at"])
                if type(number) is not int or type(size) is not int or created.tzinfo is None:
                    raise ValueError
                result[group][number] = created, commit.lower(), size
        except (KeyError, TypeError, ValueError):
            raise SystemExit("GET actions/caches returned invalid archive data") from None
    return result


def later_commits(push, ref):
    # GitHub REST, Compare two commits. Only an advance of the default branch proves a later save.
    # An archive creation time alone cannot distinguish a later push from a rerun of an older one.
    branch = quote(ref.removeprefix("refs/heads/"), safe="")
    try:
        return {commit["sha"] for page in pages(f"compare/{push}...{branch}")
                if page["status"] == "ahead" for commit in page["commits"]}
    except (KeyError, TypeError):
        raise SystemExit("GET compare returned invalid commit data") from None


def main():
    ref, push = os.environ["GITHUB_REF"], os.environ["GITHUB_SHA"]
    later = None
    for group, entries in groups(ref).items():
        # A restore by prefix takes the newest complete save. GitHub gives no order within a tie.
        newest = max(created for created, _, _ in entries.values())
        commits = {commit for created, commit, _ in entries.values() if created == newest}
        older = [(number, size) for number, (created, _, size) in entries.items() if created < newest]
        if older and group not in INDEPENDENT and push not in commits:
            if later is None:
                later = later_commits(push, ref)
            if commits.isdisjoint(later):
                older = []
        count = total = 0
        for number, size in older:
            if request("DELETE", f"actions/caches/{number}"):
                count += 1
                total += size
        noun = "archive" if count == 1 else "archives"
        print(f"{PREFIX}{group} deleted {count} {noun} ({total} bytes)")


if __name__ == "__main__":
    main()

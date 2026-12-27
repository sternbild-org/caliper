"""Check the documentation that names files in a pull request.

Run from the repository root with python -m tools.docs.check_doc_changes.
The check reads local Git objects and the event file without a checkout.
It keeps all state in one call and returns 1 for a missing reason or 2 for input errors.
"""

import json
import os
import posixpath
import re
import subprocess
import sys
from dataclasses import dataclass, field
from itertools import batched, chain
from pathlib import Path

from tools.boundaries.git_base import base_texts, git
from tools.docs import check_doc_references as references

REASON = "No documentation page changes: "


@dataclass
class Impact:
    files: set[str]
    pages: set[str]
    updated: set[str]
    locations: set[tuple[str, str, int]] = field(default_factory=set)

    @property
    def requires_reason(self) -> bool:
        return bool(self.files and not self.updated)


def named_files(text: str) -> dict[str, set[int]]:
    """Return the lines that name each repository path on this page."""
    lines = {}
    for number, _, spans in references.page_references(text):
        for _, path in spans:
            if path is not None:
                lines.setdefault(posixpath.normpath(path), set()).add(number)
    return lines


def impact(root: Path, base: str, head: str) -> Impact:
    # Exclude changes on the base branch. A runner can have a merge commit checked out.
    start = git(root, "merge-base", base, head).decode().strip()
    # A delete and an add retain both names even when Git cannot infer a rename.
    diff = git(root, "diff", "--no-renames", "--raw", "-z", start, head, "--")
    changed = set()
    # Each raw record has a header and a path. Git mode 100 denotes a regular file.
    for header, path in batched(os.fsdecode(diff).split("\0")[:-1], 2):
        old, new, *_ = header.removeprefix(":").split()
        if old.startswith("100") or new.startswith("100"):
            changed.add(path)
    locations = set()

    def is_page(path: str) -> bool:
        return path.startswith("docs/") and path.endswith(".md")

    # Read old references before a move or deletion and new references in changed pages.
    # Only exact files in the diff can match. A folder names none of its children.
    before = base_texts(root, start, is_page)
    after = base_texts(root, head, lambda path: path in changed and is_page(path))
    for page, text in chain(before, after):
        for path, lines in named_files(text).items():
            if path in changed:
                locations.update((path, page, number) for number in lines)
    files = {path for path, _, _ in locations}
    pages = {page for _, page, _ in locations}
    return Impact(files, pages, pages & changed, locations)


def has_reason(body: str | None) -> bool:
    """Count only a completed line in the visible description, outside examples."""
    visible = re.sub(r"<!--.*?(?:-->|\Z)", "", body or "", flags=re.DOTALL)
    reasons = [
        line.removeprefix(REASON).strip()
        for _, line in references.outside_fences(visible)
        if line.startswith(REASON)
    ]
    return sum(bool(reason) and not reason.startswith(("<reason>", "[ ]", "(state why below)"))
               for reason in reasons) == 1


def main() -> int:
    try:
        event = json.loads(Path(os.environ["GITHUB_EVENT_PATH"]).read_text(encoding="utf-8"))
        request = event["pull_request"]
        result = impact(Path.cwd(), request["base"]["sha"], request["head"]["sha"])
        reason = has_reason(request["body"])
    except (KeyError, TypeError, ValueError, OSError, subprocess.CalledProcessError) as error:
        print(f"Cannot read the pull request or its Git history: {error}", file=sys.stderr)
        return 2

    if not result.files:
        print("No documentation page names a changed file.")
        return 0
    for path, page, number in sorted(result.locations):
        print(f"{page}:{number}: {path}")
    if result.requires_reason and not reason:
        print(f"Update an affected page or add one line to the pull request:\n{REASON}<reason>")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

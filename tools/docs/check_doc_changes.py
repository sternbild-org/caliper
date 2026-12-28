"""Check the documentation that names files changed on a branch.

Run from the repository root with python3 tools/docs/check_doc_changes.py --base <commit>.
The check reads only local Git objects. It returns 1 for a missing reason or 2 for input errors.
"""

import argparse
import os
import posixpath
import subprocess
import sys
from dataclasses import dataclass, field
from itertools import batched, chain
from pathlib import Path

if not __package__:
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from tools.boundaries.git_base import base_texts, git, resolve
from tools.docs import check_doc_references as references

TRAILER = "Docs-Unchanged"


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
    for number, _, codes in references.page_references(text):
        for code in codes:
            path = references.inline_path(code)
            if path is not None:
                lines.setdefault(posixpath.normpath(path), set()).add(number)
    return lines


def impact(root: Path, base: str, head: str) -> Impact:
    # Exclude changes that belong only to the base branch.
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

    # Read old references before a move or deletion and new references in changed pages.
    # Only exact files in the diff can match. A folder names none of its children.
    before = base_texts(root, start, references.is_page)
    after = base_texts(root, head, lambda path: path in changed and references.is_page(path))
    for page, text in chain(before, after):
        for path, lines in named_files(text).items():
            if path in changed:
                locations.update((path, page, number) for number in lines)
    files = {path for path, _, _ in locations}
    pages = {page for _, page, _ in locations}
    return Impact(files, pages, pages & changed, locations)


def has_reason(value: str) -> bool:
    """An empty trailer or an unfilled prompt gives no reason."""
    reason = value.strip().casefold()
    return bool(reason) and not reason.startswith(("<reason>", "[ ]", "(state why below)", "<!--"))


def range_has_reason(root: Path, base: str, head: str) -> bool:
    # Git identifies trailers and unfolds continuations into one line per value.
    values = git(root, "log", f"--format=%(trailers:key={TRAILER},valueonly,unfold)", f"{base}..{head}", "--")
    return any(has_reason(value) for value in values.decode().splitlines())


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--base", required=True, help="base commit of the change")
    parser.add_argument("--head", default="HEAD", help="commit to check (default: HEAD)")
    args = parser.parse_args(argv)
    root = Path.cwd()
    try:
        base = resolve(root, args.base, "Documentation check")
        head = resolve(root, args.head, "Documentation check")
        result = impact(root, base, head)
        missing = result.requires_reason and not range_has_reason(root, base, head)
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        print(f"Cannot read Git history: {error}", file=sys.stderr)
        return 2

    if not result.files:
        print("No documentation page names a changed file.")
        return 0
    for path, page, number in sorted(result.locations):
        print(f"{page}:{number}: {path}")
    if missing:
        print(f"Update an affected page or add a commit trailer:\n{TRAILER}: <reason>")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

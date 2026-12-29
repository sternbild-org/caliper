"""Read the source tree of a base commit, for the checks that reject a new case.

Such a check counts its cases at the base commit and in the working tree. It
stores no list, thus a branch that moves or splits a file edits nothing for it.
"""

from collections import Counter
from collections.abc import Callable, Iterator
import os
from pathlib import Path
import subprocess


def git(root: Path, *args: str, stdin: bytes | None = None) -> bytes:
    return subprocess.run(["git", "-C", str(root), *args], input=stdin, capture_output=True, check=True).stdout


def resolve(root: Path, base: str | None, check: str) -> str:
    """Return the commit that a check compares with: base, or the merge base with origin/main."""
    if base is None:
        # HEAD would hide the growth of a commit that this branch already holds.
        try:
            base = git(root, "merge-base", "HEAD", "origin/main").decode().strip()
        except (OSError, subprocess.CalledProcessError):
            raise ValueError(
                f"{check} cannot find its base: HEAD has no merge base with origin/main. "
                "Run `git fetch origin main`, or pass --base <commit>."
            ) from None
    try:
        return git(root, "rev-parse", "--verify", "--quiet", f"{base}^{{commit}}").decode().strip()
    except (OSError, subprocess.CalledProcessError):
        raise ValueError(
            f"{check} cannot find the base commit {base!r} in this checkout. "
            f"Run `git fetch origin {base}`, or check out with the full history (fetch-depth: 0)."
        ) from None


def tree_files(root: Path) -> list[str]:
    """Return the sorted paths of the files that Git tracks or would track under root.

    Ignored local output is never a case. A folder outside Git, such as a
    source archive or a test fixture, gives all its files.
    """
    if (root / ".git").exists():
        try:
            listed = git(root, "ls-files", "-z", "--cached", "--others", "--exclude-standard")
            return sorted({name for name in listed.decode("utf-8", errors="replace").split("\0") if name})
        except (OSError, subprocess.CalledProcessError):
            pass
    return sorted(
        Path(folder, name).relative_to(root).as_posix() for folder, _, names in os.walk(root) for name in names
    )


def tree_texts(root: Path, reads: Callable[[str], bool]) -> Iterator[tuple[str, str]]:
    """Yield the path and text of each file of the working tree that the check reads."""
    for name in tree_files(root):
        path = root / name
        # A link is not text of its own, and base_texts skips links too.
        if reads(name) and path.is_file() and not path.is_symlink():
            # The same decode as base_texts, with no newline translation, thus both sides match.
            yield name, path.read_bytes().decode("utf-8", errors="replace")


def base_texts(root: Path, commit: str, reads: Callable[[str], bool]) -> Iterator[tuple[str, str]]:
    """Yield the path and text of each file of a commit that the check reads."""
    for path, data in base_blobs(root, commit, reads):
        yield path, data.decode("utf-8", errors="replace")


def base_blobs(root: Path, commit: str, reads: Callable[[str], bool]) -> Iterator[tuple[str, bytes]]:
    """Keep the original bytes for readers that also use binary fixtures."""
    blobs: list[tuple[str, bytes]] = []
    for record in git(root, "ls-tree", "-r", "-z", "--full-tree", commit).split(b"\0"):
        if not record:
            continue
        meta, _, name = record.partition(b"\t")
        mode, kind, obj = meta.split(b" ")
        path = name.decode("utf-8", errors="replace")
        # 120000 is a link and a commit entry is a submodule. Neither is text of the repository.
        if kind == b"blob" and mode != b"120000" and reads(path):
            blobs.append((path, obj))
    # One git process reads every blob, because one process per file is slow on a large tree.
    data = git(root, "cat-file", "--batch", stdin=b"".join(obj + b"\n" for _, obj in blobs))
    pos = 0
    for path, _ in blobs:
        header_end = data.index(b"\n", pos)
        size = int(data[pos:header_end].split(b" ")[2])
        start = header_end + 1
        yield path, data[start : start + size]
        pos = start + size + 1


def growth(
    now: dict[str, Counter[str]], then: dict[str, Counter[str]]
) -> Iterator[tuple[str, int, int, list[str]]]:
    """Yield each detail with more uses, both totals and the paths that gained a use."""
    for detail, files in sorted(now.items()):
        before = then.get(detail, Counter())
        # A move or split preserves the total of one detail. A removal
        # cannot offset an addition of a different detail.
        current, base = files.total(), before.total()
        if current > base:
            yield detail, current, base, sorted(files - before)

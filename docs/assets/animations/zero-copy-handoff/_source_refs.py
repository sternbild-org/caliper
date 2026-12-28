"""Resolve source citations for the zero-copy animation at HEAD."""

import subprocess
from functools import cache
from pathlib import Path


@cache
def _source(path):
    return subprocess.check_output(
        ["git", "show", f"HEAD:{path}"], cwd=Path(__file__).parent, encoding="utf-8"
    ).splitlines()


def resolve(spec):
    """Find the unique match in a file or the first match from an anchor."""
    path, needle, *anchor = spec
    lines = _source(path)
    start = 0
    if anchor:
        start = next(i for i, line in enumerate(lines) if anchor[0] in line)
    hits = [i for i, line in enumerate(lines) if i >= start and needle in line]
    if not hits or (not anchor and len(hits) > 1):
        raise SystemExit(f"{path}: {needle!r} found {len(hits)} times")
    i = hits[0]
    return {"f": Path(path).name, "p": path, "ln": i + 1, "code": lines[i].strip()}

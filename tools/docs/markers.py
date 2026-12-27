"""Read markers on numbered lines of Markdown.

Each caller supplies its states and kinds. Each call keeps its own data
and raises ValueError with the line number for an invalid marker.
"""

import re
from collections.abc import Iterator
from dataclasses import dataclass

_SINGLE = re.compile(r"<!-- ([a-z]+(?: [a-z]+)*)(?:: (.+?))? -->")


@dataclass(frozen=True)
class Block:
    start: int
    end: int
    state: str
    key: str


def blocks(lines: dict[int, str], states: set[str]) -> Iterator[Block]:
    """Pair the markers before any replacement. A block cannot have two owners."""
    if not states:
        return
    names = "|".join(map(re.escape, states))
    marker = re.compile(rf"<!-- (BEGIN|END) ({names}) (.+?) -->")
    prefix = re.compile(rf"\s*<!--\s*(?:BEGIN|END)\s+(?:{names})\b")
    opened = None
    seen = set()
    for number, line in lines.items():
        match = marker.fullmatch(line)
        if not match:
            if prefix.match(line):
                raise ValueError(f"line {number}: invalid marker {line!r}")
            continue
        edge, state, key = match.groups()
        if edge == "BEGIN":
            if opened or line in seen:
                raise ValueError(f"line {number}: nested or duplicate block {key}")
            opened = number, state, key
            seen.add(line)
        else:
            if not opened or opened[1:] != (state, key):
                raise ValueError(f"line {number}: unmatched marker {line}")
            yield Block(opened[0], number, state, key)
            opened = None
    if opened:
        raise ValueError(f"line {opened[0]}: missing END for {opened[2]}")


def single(line: str, number: int, kinds: set[str]) -> tuple[str, str | None] | None:
    """Return the kind and optional text. Ignore comments that belong to other tools."""
    comment = line.lstrip()
    if not comment.startswith("<!-- "):
        return None
    match = _SINGLE.fullmatch(line)
    if match and match[1] in kinds:
        kind, text = match.groups()
        if text is None or text.strip():
            return kind, text
    if any(comment.startswith(f"<!-- {kind}") for kind in kinds):
        raise ValueError(f"line {number}: invalid marker {line!r}")
    return None

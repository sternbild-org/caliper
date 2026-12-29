"""Data returned by read(name: str, root: Path) in each source reader."""

from collections.abc import Collection, Sequence
from dataclasses import dataclass
from pathlib import Path


@dataclass(frozen=True)
class Table:
    """All columns of a generated table, or just the facts of a checked table."""

    columns: Sequence[str]
    rows: Sequence[Sequence[str]]
    sources: Sequence[str | Path]
    code: Collection[str] = ()
    # Authored Markdown can contain literal angle brackets inside code spans.
    markup: Collection[str] = ()

"""Publish complete files and folders by a rename within their parent.

Each writer owns its sibling. A forced stop can leave that sibling in place.
"""
import os
import shutil
from contextlib import contextmanager
from pathlib import Path
from uuid import uuid4


def _sibling(target: Path) -> Path:
    return target.with_name(f".{target.name}.{uuid4().hex}.tmp")


@contextmanager
def whole_file(target: Path, *, encoding: str | None = None):
    """Close the stream before replacement and keep the caller's normal creation mode."""
    stage = _sibling(target)
    stream = stage.open("xb" if encoding is None else "x", encoding=encoding)
    try:
        with stream:
            yield stream
        os.replace(stage, target)
    except BaseException:
        stage.unlink(missing_ok=True)
        raise


@contextmanager
def whole_directory(target: Path):
    """Keep all files of a new index together until the last close."""
    stage = _sibling(target)
    stage.mkdir(parents=True)
    try:
        yield stage
        os.replace(stage, target)
    except BaseException:
        shutil.rmtree(stage, ignore_errors=True)
        raise

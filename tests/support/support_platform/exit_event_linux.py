"""The exit of a process as a descriptor of the process."""
from __future__ import annotations

import os


def exit_event(pid: int) -> int | None:
    """A descriptor that is readable when the process ends, or None when it has ended."""
    try:
        return os.pidfd_open(pid)
    except ProcessLookupError:
        return None

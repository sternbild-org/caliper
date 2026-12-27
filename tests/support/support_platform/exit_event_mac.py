"""The exit of a process as an event of a kernel queue."""
from __future__ import annotations

import os
import select


def exit_event(pid: int) -> int | None:
    """A descriptor that is readable when the process ends, or None when it has ended."""
    queue = select.kqueue()
    try:
        queue.control([select.kevent(pid, select.KQ_FILTER_PROC, select.KQ_EV_ADD, select.KQ_NOTE_EXIT)], 0)
        return os.dup(queue.fileno())
    except ProcessLookupError:
        return None
    finally:
        queue.close()

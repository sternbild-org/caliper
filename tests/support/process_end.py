"""End of the processes that a test, an acceptance driver or a benchmark started."""
from __future__ import annotations

import os
import select
import signal
import subprocess
import sys

# The time after which a test counts as stuck. Rust libtest, library/test/src/time.rs,
# TEST_WARN_TIMEOUT_S. The long-test notice (conftest.py) uses the same time.
STUCK_S = 60


class StuckProcess(AssertionError):
    """A process did not end after the request to end, thus SIGKILL ended it."""


def _exit_event(pid: int) -> int | None:
    """A descriptor that is readable when the process ends, or None when it has ended."""
    if sys.platform != "darwin":
        try:
            return os.pidfd_open(pid)
        except ProcessLookupError:
            return None
    queue = select.kqueue()
    try:
        queue.control([select.kevent(pid, select.KQ_FILTER_PROC, select.KQ_EV_ADD, select.KQ_NOTE_EXIT)], 0)
        return os.dup(queue.fileno())
    except ProcessLookupError:
        return None
    finally:
        queue.close()


def _follows_request(pid: int) -> bool:
    """Ask the process to end and wait for its exit. False when only SIGKILL ended it."""
    if sys.platform == "win32":
        os.kill(pid, signal.SIGTERM)   # Windows has no request: this call ends the process
        return True
    ended = _exit_event(pid)
    if ended is None:
        return True
    try:
        os.kill(pid, signal.SIGTERM)
        os.kill(pid, signal.SIGCONT)   # a stopped process handles SIGTERM only after it continues
        exit_event = select.poll()
        exit_event.register(ended, select.POLLIN)
        if exit_event.poll(STUCK_S * 1000):
            return True
        os.kill(pid, signal.SIGKILL)
        exit_event.poll()
        return False
    except ProcessLookupError:
        return True
    finally:
        os.close(ended)


def end_processes(*processes) -> None:
    """End each process in order: SIGTERM, then a wait for the exit.

    A process that handles SIGTERM closes its windows and removes its shared memory. A process
    that does not follow gets SIGKILL, and the call raises StuckProcess after it ended all of them.

    An item is a subprocess.Popen, a multiprocessing.Process, the id of a process that this
    process did not start, or None. The caller reads the output of a child that can fill its pipe.
    """
    stuck = []
    for process in processes:
        if process is None:
            continue
        child = isinstance(process, subprocess.Popen)
        if isinstance(process, int):
            pid = process
        elif process.poll() is None if child else process.is_alive():
            pid = process.pid
        else:
            continue
        if not _follows_request(pid):
            stuck.append(pid)
        if child:
            process.wait()
        elif not isinstance(process, int):
            process.join()
    if stuck:
        raise StuckProcess(f"these processes did not end after SIGTERM, and SIGKILL ended them: {stuck}")

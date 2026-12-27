"""End of the processes that a test, an acceptance driver or a benchmark started."""
from __future__ import annotations

import os
import select
import signal
import subprocess
import sys

if __package__:
    from .support_platform import exit_event, has_end_request
else:
    from support_platform import exit_event, has_end_request

# The time after which a notice names what still runs. It stops and fails nothing.
# Rust libtest, library/test/src/time.rs, TEST_WARN_TIMEOUT_S. conftest.py uses it also.
NOTICE_S = 60


def _end(pid: int) -> None:
    """Ask the process to end and wait for its exit."""
    if not has_end_request:
        os.kill(pid, signal.SIGTERM)   # this call ends the process
        return
    ended = exit_event(pid)
    if ended is None:
        return
    try:
        os.kill(pid, signal.SIGTERM)
        os.kill(pid, signal.SIGCONT)   # a stopped process handles SIGTERM only after it continues
        exited = select.poll()
        exited.register(ended, select.POLLIN)
        if not exited.poll(NOTICE_S * 1000):
            print(f"process {pid} still runs {NOTICE_S} seconds after SIGTERM, and the wait continues",
                  file=sys.stderr, flush=True)
            exited.poll()
    except ProcessLookupError:
        pass
    finally:
        os.close(ended)


def end_processes(*processes) -> None:
    """End each process in order: SIGTERM, then a wait for the exit.

    A process that handles SIGTERM closes its windows and removes its shared memory. The wait has
    no limit, and a notice names a process that still runs after NOTICE_S.

    An item is a subprocess.Popen, a multiprocessing.Process, the id of a process that this
    process did not start, or None. The caller reads the output of a child that can fill its pipe.
    """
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
        _end(pid)
        if child:
            process.wait()
        elif not isinstance(process, int):
            process.join()

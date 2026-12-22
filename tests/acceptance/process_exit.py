"""Orderly shutdown for processes that the acceptance drivers own."""

from contextlib import closing
import os
import select
import signal
import subprocess


def stop_process(process: subprocess.Popen | None) -> int | None:
    if process is None:
        return None
    if process.poll() is None:
        process.terminate()
    return process.wait()


def stop_descendant(pid: int) -> None:
    """The app was the parent. Watch the kernel exit before sending SIGTERM."""
    try:
        if hasattr(os, "pidfd_open"):
            fd = os.pidfd_open(pid)
            try:
                exits = select.poll()
                exits.register(fd, select.POLLIN)
                signal.pidfd_send_signal(fd, signal.SIGTERM)
                exits.poll()
            finally:
                os.close(fd)
        else:
            with closing(select.kqueue()) as exits:
                watch = select.kevent(pid, filter=select.KQ_FILTER_PROC, flags=select.KQ_EV_ADD,
                                      fflags=select.KQ_NOTE_EXIT)
                exits.control([watch], 0)
                os.kill(pid, signal.SIGTERM)
                exits.control(None, 1)
    except ProcessLookupError:
        # The process exited before the watch or signal reached it.
        return

"""Owner of the shared memory names of one live session.

``SessionTransport.open`` starts this file as a small process beside the script. A name in POSIX
shared memory keeps its pages until a process removes it, thus a script that SIGKILL ends leaves
its names. This process waits for the end of the script and then removes the names that are left.
The kernel reports that end, so each way in which a script can end has the same result.

The wait imports nothing of Caliper. The extension loads only after the script ended without a
close, thus the process costs an idle interpreter while the script runs.

Usage: python -I -S _live_names.py <extension file> <session> <script pid>
A byte on standard input says that the script closed the session and removed its names.
"""
import importlib.util
import os
import select
import sys

_CLOSED = 0  # the file descriptor on which the script reports the close


def _script_ended(pid: int) -> bool:
    """Wait for the close of the session or the end of the script. ``True`` for the end."""
    try:
        if sys.platform == "darwin":
            queue = select.kqueue()
            queue.control([
                select.kevent(pid, select.KQ_FILTER_PROC, select.KQ_EV_ADD, select.KQ_NOTE_EXIT),
                select.kevent(_CLOSED, select.KQ_FILTER_READ, select.KQ_EV_ADD),
            ], 0)

            def ready():
                return {event.ident for event in queue.control(None, 1)}

            def forget_close():
                queue.control([select.kevent(_CLOSED, select.KQ_FILTER_READ, select.KQ_EV_DELETE)], 0)
        else:
            poll = select.poll()
            script = os.pidfd_open(pid)
            poll.register(script, select.POLLIN)
            poll.register(_CLOSED, select.POLLIN)

            def ready():
                return {pid if fd == script else fd for fd, _ in poll.poll()}

            def forget_close():
                poll.unregister(_CLOSED)
    except ProcessLookupError:
        return True
    # The script is the parent. Another parent here means that it ended before the watch began.
    if os.getppid() != pid:
        return True
    while True:
        events = ready()
        if _CLOSED in events:
            if os.read(_CLOSED, 1):
                return False
            # The pipe closed without a report. Only the kernel states the end of the script.
            forget_close()
        if pid in events:
            return True


def main(extension: str, session: str, pid: int) -> None:
    if not _script_ended(pid):
        return
    spec = importlib.util.spec_from_file_location("_live", extension)
    live = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(live)
    # Another process can remove the names at the same time, thus the names decide.
    if not live.reclaim_ended_session(session, pid) and live.shm_exists(f"/{session}-ctl"):
        sys.exit(f"caliper: the shared memory names of the ended session {session} stay")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2], int(sys.argv[3]))

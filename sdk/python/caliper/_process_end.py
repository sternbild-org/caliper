"""Handle process signals and close the active run at interpreter exit."""

import os
import signal
import sys

import caliper
from caliper import _convert, _platform
from caliper._route_registry import ROUTES as _ROUTES


def _terminate(signum, frame) -> None:
    # Unwind the interrupted operation before the exit handler takes its locks.
    # The shell convention for an exit due to a signal is 128 + its number.
    server = getattr(sys.modules.get(__package__ + "._net"), "_producer", None)
    if server is not None:
        if server._end_reason is not None:
            # A signal can interrupt the thread that submits the last batch.
            # Wake the drain without waiting for this same thread to finish.
            server._request_abort()
            return
        server.set_interrupted(True)
    raise SystemExit(128 + signum)


def _update_sigterm() -> None:
    def active():
        # The network route stays alive through the drain after close()
        # clears the route list. A second stop must still reach it.
        return _ROUTES.current() or getattr(sys.modules.get(__package__ + "._net"), "_producer", None)

    # A worker can open the only route. Its removal on the main thread
    # must not install a handler for the first time.
    _platform.update_sigterm(active, _terminate, install=bool(_ROUTES.current()))


def _close_details() -> None:
    ctl = vars(caliper).get("_CTL")
    if ctl is None:
        return
    # Python runs a signal handler only after a native call returns. Wait again after each Ctrl-C
    # so interpreter exit does not leave caliper.details in native code.
    interrupt = None
    while True:
        try:
            ctl._details_worker.close()
            break
        except KeyboardInterrupt as e:
            interrupt = e
    if interrupt is not None:
        raise interrupt


def _exit() -> None:
    server = getattr(sys.modules.get(__package__ + "._net"), "_producer", None)
    # _terminate also sets _interrupted during this hook. Only a signal
    # that unwound the script before the hook already set its status.
    unwound = getattr(server, "_interrupted", False)
    status = None
    # Python runs a signal handler only after a native call returns (documentation of the module
    # signal, "Execution of Python signal handlers"). Thus Ctrl-C does not end a compile on this
    # thread, and here it does not end the wait for the compile on the program thread. Without that
    # wait the process can abort (ProgramsPort.close).
    interrupt = None
    while True:
        try:
            if server is not None:
                server.mark_exiting()
            try:
                caliper.close()
            finally:
                if server is not None:
                    server.abort()     # Ctrl-C can interrupt an earlier close
                # Event destructors need torch intact. Only exit ends the retained scenes.
                _convert.finish_uploads()
                scenes = sys.modules.get(__package__ + "._scene_state")
                if scenes is not None:
                    scenes.forget_all()
            break
        except KeyboardInterrupt as e:
            interrupt = e
        except SystemExit as e:
            if e.code != 128 + signal.SIGTERM:
                raise
            status = e.code
    # Python ignores SystemExit from atexit. The drain records SIGTERM
    # itself, but outside the drain _terminate raises SystemExit.
    if status is None:
        status = getattr(server, "_term_status", None)
    if status is not None and not unwound:
        _close_details()
        _ROUTES.publisher().stop()
        # Like multiprocessing, flush output from earlier hooks before _exit.
        for stream in (sys.stdout, sys.stderr):
            try:
                stream.flush()
            except (AttributeError, ValueError, OSError):
                pass  # A stream can be absent, closed or disconnected.
        os._exit(status)
    if interrupt is not None:
        raise interrupt                # Python reports it and keeps the status of the script


def _stop_details() -> None:
    caliper._CTL._details_worker.close(wait=False)

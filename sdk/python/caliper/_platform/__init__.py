"""Select host services at the Python boundary."""

import os
import sys


def host(name: str | None = None):
    # The capacity and launch probes also accept an explicit target for offline reports.
    name = sys.platform if name is None else name
    if name == "darwin":
        from . import system_mac as system
    elif name.startswith("linux"):
        from . import system_linux as system
    elif name.startswith("win"):
        from . import system_win as system
    else:
        from . import system_other as system
    return system


def streams():
    # Import the fork hooks only when a network sender loads its stream registry.
    if sys.platform == "linux":
        from . import streams_linux as registry
    else:
        from . import streams_legacy as registry
    return registry


def update_sigterm(active, terminate) -> None:
    # Only POSIX delivers SIGTERM to the script on a process stop.
    if os.name == "posix":
        from . import system_posix
        system_posix.update_sigterm(active, terminate)


def socket_error_text(error: OSError) -> str:
    if sys.platform == "win32":
        from . import system_win as system
    else:
        from . import system_posix as system
    return system.socket_error_text(error)


def peak_resident_reader():
    # Probe once when the memory guard loads. Windows has no resource module.
    try:
        import resource
    except ImportError:
        from . import system_win
        return system_win.peak_resident_bytes

    def peak_resident_bytes() -> int:
        value = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
        return int(value * host().rss_unit)

    return peak_resident_bytes


def watch_script(pid: int, closed: int):
    # The live client uses a process event on macOS and a PID descriptor on Linux.
    if sys.platform == "darwin":
        from . import system_mac as watcher
    else:
        from . import system_linux as watcher
    return watcher.watch_script(pid, closed)

"""Select host services at the Python boundary."""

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

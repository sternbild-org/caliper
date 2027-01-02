"""Open and close routes and report the state of their views."""

from __future__ import annotations

import os
import sys
import time

import caliper
from caliper import _dataview
from caliper._ring import LOCK
from caliper._route_registry import ROUTES as _ROUTES


class _SessionUnavailable(RuntimeError):
    pass


def _script_name() -> str:
    arg0 = sys.argv[0] if sys.argv and sys.argv[0] else ""
    return os.path.basename(arg0) or "python"


def session(auto_launch: bool = False, viewer_path: str | None = None,
            script_name: str | None = None):
    """Open the live session, or return the open one.

    Attach to the session from Caliper App (F4) or from
    `caliper-viewer`. The first view call of a script opens it implicitly with
    `auto_launch=False`, unless `CALIPER_SESSION=0`.

    Args:
        auto_launch (bool): `True` also spawns `caliper-viewer --session <token>`, unless a spawned
            viewer is running or a viewer is attached.
        viewer_path (str | None): Overrides the viewer binary.
        script_name (str | None): The name that viewers show. `None` takes the basename of
            `sys.argv[0]`.

    Returns:
        caliper.live.SessionTransport: The open session.

    Raises:
        RuntimeError: When the build has no session transport.
    """
    with LOCK:
        route = _ROUTES.session()
        if route is not None and not route.closed:
            tr = route.transport
            if not tr.closed:
                if auto_launch and not tr.viewer_alive():
                    tr.launch_viewer()
                return tr
            route.close()
        try:
            from .live import SessionTransport
        except ImportError as e:
            raise _SessionUnavailable(
                "the live session transport is not available in this build "
                f"(caliper.live.SessionTransport is missing: {e})") from None
        tr = SessionTransport.open(auto_launch=auto_launch, viewer_path=viewer_path,
                                   script_name=script_name or _script_name())
        _ROUTES.set_session(tr)
        return tr


def flush(timeout: float = 5.0) -> int:
    """Publish every pending snapshot and poll their GPU events.

    The call is not for the training loop.

    Args:
        timeout (float): Seconds to wait at most.

    Returns:
        int: How many snapshots are still pending after `timeout`.
    """
    with LOCK:
        return sum(r.ring.flush(timeout=timeout) for r in _ROUTES.current() if _has_viewer(r.transport))


def _has_viewer(transport) -> bool:
    """A viewer is attached to the route. The network transport's attached()
    also says whether its next tick is due, which a flush must not wait for:
    right after a step's view calls it is not, and the step's gathered series
    values would wait for the next call."""
    n = getattr(transport, "n_attached", None)
    return n > 0 if n is not None else transport.attached()


def spin(seconds: float | None = None) -> None:
    """Flush pending snapshots, then keep the view alive.

    With a window, run its event loop until it closes or `seconds` pass. With a session, wait
    until the viewer exits or `seconds` pass. The wait ends at once when no viewer is attached
    and none was spawned.

    Args:
        seconds (float | None): Seconds to wait at most. `None` waits without a limit.

    Raises:
        RuntimeError: When a window is open and the call is not on the main thread.
    """
    flush()
    w = _ROUTES.window()
    if w is not None and not w.closed and not w.sync:
        w.loop(seconds)
        return
    s = _ROUTES.session()
    if s is not None and not s.closed:
        s.transport.wait_viewer(timeout=seconds)
        return
    if w is not None and not w.closed:
        w.core.frame()
    elif seconds:
        time.sleep(seconds)


def close() -> None:
    """Close every route: the window, the offscreen canvas and the session.

    The next view call opens a new session. The call also runs at interpreter exit.
    On POSIX, Caliper Py installs its SIGTERM handler if the main thread
    opens a route with the default SIGTERM action. During a network drain
    on that thread, SIGTERM closes the routes and gives status 143.
    A handler of the script for SIGTERM or SIGINT, or an active event loop,
    prevents the wait for stop signals. Handlers for other signals can still run.
    """
    with LOCK:
        w, s, extras = _ROUTES.release()
    if w is not None:
        w.close()
    if s is not None:
        s.close()
    for r in extras:
        r.close()


def remove(name: str) -> bool:
    """Remove view `name` from every route.

    Args:
        name (str): The view id.

    Returns:
        bool: `True` if the in-process core had the view.
    """
    found = False
    _dataview.REGISTRY.remove(name)
    sc = sys.modules.get(__package__ + "._scene")     # scenes, when a script made one
    if sc is not None:
        sc.forget(name)
    caliper._CTL.forget_view(name)
    with LOCK:
        for r in _ROUTES.current():
            r.ring.forget(name)
        w = _ROUTES.window()
        if w is not None and not w.closed:
            try:
                found = w.core.live_view_remove(name) or found
            except RuntimeError:
                pass
            try:
                w.core.view_remove(name)
                found = True
            except RuntimeError:
                pass
    return found


def stats() -> dict:
    """Return the ring counters per route plus the render stats of the window.

    The call works without a core. The result has one entry per route. The key `"session"`
    holds `ring` counters and `transport` (the result of
    [`SessionTransport.stats()`][caliper.live.SessionTransport.stats]). The key `"window"` holds
    `ring` plus the render stats below. Any other route has its `repr` as key.

    The ring counters are `taken`, `published`, `skipped` (rate limit), `ring_full`,
    `superseded` (a newer snapshot completed first), `appended` (series values), `allocs` and
    `recreated`.

    The window render stats are `running`, `fps`, `frames`, `published`, `superseded`,
    `drawn`, `deferred_takes`, `errors`, `last_error`, `stats_unreadable`, `nonfinite_range`,
    `queued`, `max_frame_gap_ms`, `events_applied` and `heatmap_live_apply`. The sample lists
    are `latency_ms` (snapshot to first frame drawn with it), `tick_ms` and `frame_gap_ms`.
    `Window.stats(reset=True)` clears them.

    Returns:
        dict: The stats per route.
    """
    with LOCK:
        out = {}
        for r in _ROUTES.current():
            key = "window" if r is _ROUTES.window() else ("session" if r is _ROUTES.session() else repr(r))
            d = {"ring": dict(r.ring.counters)}
            if r is _ROUTES.window() and not r.closed:
                d.update(r.stats())
            elif hasattr(r.transport, "stats"):
                d["transport"] = r.transport.stats()
            out[key] = d
        return out

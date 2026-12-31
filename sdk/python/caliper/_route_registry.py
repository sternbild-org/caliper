"""Own the active snapshot routes and publish their rings under the shared lock."""

from __future__ import annotations

import atexit
import os
import warnings

import caliper
from caliper import _env_gen
from caliper._ring import DEFAULT_RATE_HZ, LOCK, Publisher, SnapshotRing


class _Route:
    """A transport and the ring that feeds it (session and test transports;
    the in-process Window is its own route)."""
    sync = False

    def __init__(self, transport, rate: float, on_pending):
        self.transport = transport
        self.ring = SnapshotRing(transport, rate, on_pending=on_pending)
        bind_ring = getattr(transport, "_bind_ring", None)
        if bind_ring is not None:
            bind_ring(self.ring)
        self.closed = False

    def close(self) -> None:
        with LOCK:
            if self.closed:
                return
            self.closed = True
            try:
                self.ring.flush(timeout=1.0)
            except Exception:
                pass
        # The transport marks its end first. A viewer keeps the views of an ended session, and drops
        # a view that an open session removes.
        close_fn = getattr(self.transport, "close", None)
        if close_fn is not None:
            close_fn()
        with LOCK:
            self.ring.close()


class RouteRegistry:
    """Writers hold LOCK. Readers can take the published tuple without the lock."""

    def __init__(self):
        self._publisher = Publisher(LOCK)
        self._routes: tuple = ()
        self._window = None
        self._session_route: _Route | None = None
        self._extra_routes: list = []
        self._auto_tried = False
        self._server = None
        self._series_tap = None

    def current(self) -> tuple:
        return self._routes

    def session(self) -> _Route | None:
        return self._session_route

    def window(self):
        return self._window

    def publisher(self) -> Publisher:
        return self._publisher

    def server(self):
        return self._server

    def series_tap(self):
        return self._series_tap

    def auto_tried(self) -> bool:
        return self._auto_tried

    def set_auto_tried(self, tried: bool) -> None:
        self._auto_tried = tried

    def auto_routes(self) -> tuple:
        """First call with no transport: open the live session (attach to app)."""
        if self._auto_tried:
            return self._routes
        with LOCK:
            if self._auto_tried:
                return self._routes
            self._auto_tried = True
            if os.environ.get(_env_gen.CALIPER_SESSION, "1") == "0":
                return self._routes
            # The optional session transport loads only on the first attempt.
            from . import _SessionUnavailable, session
            try:
                session()
            except _SessionUnavailable as e:
                warnings.warn(f"caliper: {e}; calls do nothing until caliper.window() or "
                              "caliper.offscreen() is opened", RuntimeWarning, stacklevel=3)
        return self._routes

    def set_session(self, transport) -> None:
        self._session_route = _Route(transport, DEFAULT_RATE_HZ, self._publisher.kick)
        self._publish()

    def clear_window(self) -> None:
        # Offscreen construction can fail after the previous window closes.
        self._window = None

    def set_window(self, window) -> None:
        self._window = window
        self._publish()

    def add(self, route) -> None:
        self._extra_routes.append(route)
        self._publish()

    def discard(self, route, *, refresh: bool = False) -> None:
        if route in self._extra_routes:
            self._extra_routes.remove(route)
        elif not refresh:
            return
        self._publish()

    def admit(self, route) -> None:
        self.add(route)
        self._series_tap = route.ring.tap

    def stop_admission(self, server) -> None:
        self.discard(getattr(server, "_route", None))
        if self._series_tap == server.ring.tap:
            self._series_tap = None

    def set_server(self, server) -> None:
        self._server = server

    def forget_server(self, server) -> None:
        if self._server is server:
            self._server = None

    def release(self):
        w, self._window = self._window, None
        s, self._session_route = self._session_route, None
        extras = list(self._extra_routes)
        self._extra_routes.clear()
        self._auto_tried = False
        self._publish()
        return w, s, extras

    def _publish(self) -> None:
        rs = []
        if self._session_route is not None and not self._session_route.closed:
            rs.append(self._session_route)
        if self._window is not None and not self._window.closed:
            rs.append(self._window)
        rs.extend(r for r in self._extra_routes if not r.closed)
        self._publisher.set_rings([r.ring for r in rs if not r.sync])
        self._routes = tuple(rs)
        caliper._update_sigterm()


ROUTES = RouteRegistry()
atexit.register(ROUTES.publisher().stop)


def _attach_transport(transport, rate: float = DEFAULT_RATE_HZ) -> _Route:
    """Route every call to ``transport`` too (implements caliper._ring.Transport)."""
    with LOCK:
        r = _Route(transport, rate, ROUTES.publisher().kick)
        ROUTES.add(r)
        return r


def _detach_transport(route: _Route) -> None:
    with LOCK:
        ROUTES.discard(route, refresh=True)
    route.close()

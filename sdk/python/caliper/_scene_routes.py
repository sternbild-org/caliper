"""Network routes and subscriptions for scene calls."""
from __future__ import annotations

import warnings

from ._scene_state import SCENES, SceneState


class _SceneRoutes:
    """Cache the scene routes for one tuple and warn once about other routes."""

    def __init__(self):
        self._cache = ((), (), False)
        self._warned = False

    def __call__(self, routes) -> tuple:
        cached = self._cache
        if cached[0] is routes:
            srs, others = cached[1], cached[2]
        else:
            from ._net_scene import route_of
            srs, others = [], False
            from ._net_ring import NetRing
            for r in routes:
                ring = getattr(r, "ring", None)
                if isinstance(ring, NetRing):        # caliper.serve() or caliper.connect()
                    srs.append(route_of(ring))
                else:
                    others = True
            srs = tuple(srs)
            self._cache = (routes, srs, others)
        if others and not srs and not self._warned:
            self._warned = True
            warnings.warn("caliper: scenes reach only caliper.serve() viewers (the notebook widget, "
                          "the browser page and a hub); the shared-memory session "
                          "and the in-process window do not show them", RuntimeWarning,
                          stacklevel=4)
        return srs


_scene_routes = _SceneRoutes()
_CALIPER = None


def _caliper():
    global _CALIPER
    import caliper
    _CALIPER = caliper
    return caliper


def attach_ring(ring) -> None:
    """A network route opened: list every scene made so far in its VIEWS."""
    from ._net_scene import route_of
    sr = route_of(ring)
    for st in list(SCENES.values()):
        sr.ensure(st)


def _ensure_routes(st: SceneState) -> tuple:
    caliper = _CALIPER or _caliper()
    routes = _scene_routes(caliper._routes or caliper._auto_routes())
    for sr in routes:
        sr.ensure(st)
    return routes


def _watching(st: SceneState, *, auto: bool = True) -> list:
    if auto:
        routes = _ensure_routes(st)
    else:
        caliper = _CALIPER or _caliper()
        routes = _scene_routes(caliper._routes)
    return [sr for sr in routes if sr.watched(st.name)]

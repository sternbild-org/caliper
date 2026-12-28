"""Check the route cache when a viewer connection changes."""

from types import SimpleNamespace
from unittest.mock import Mock

from caliper import _net_scene
from caliper._net_ring import NetRing
from caliper._scene_routes import _SceneRoutes


def test_route_changes_replace_the_cached_destination(monkeypatch):
    first, second = Mock(spec=NetRing), Mock(spec=NetRing)
    destinations = {first: object(), second: object()}
    monkeypatch.setattr(_net_scene, "route_of", destinations.__getitem__)
    routes = _SceneRoutes()
    attached = (SimpleNamespace(ring=first),)

    assert routes(attached) == (destinations[first],)
    assert routes((SimpleNamespace(ring=second),)) == (destinations[second],)
    assert routes(()) == ()

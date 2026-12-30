"""Check route cleanup and removal from a loaded scene."""

from types import SimpleNamespace

import caliper
from caliper import _dataview, _route_calls, _scene


def test_close_releases_routes_before_it_closes_them(monkeypatch):
    events = []

    def release():
        events.append("release")
        return (SimpleNamespace(close=lambda: events.append("window")),
                SimpleNamespace(close=lambda: events.append("session")),
                [SimpleNamespace(close=lambda: events.append("extra"))])

    monkeypatch.setattr(_route_calls._ROUTES, "release", release)
    _route_calls.close()
    assert events == ["release", "window", "session", "extra"]


def test_remove_forgets_the_loaded_scene_before_controls(monkeypatch):
    calls = []
    monkeypatch.setattr(_dataview.REGISTRY, "remove", lambda name: calls.append(("data", name)))
    monkeypatch.setattr(_scene, "forget", lambda name: calls.append(("scene", name)))
    monkeypatch.setattr(caliper._CTL, "forget_view", lambda name: calls.append(("controls", name)))
    monkeypatch.setattr(_route_calls._ROUTES, "current", lambda: ())
    monkeypatch.setattr(_route_calls._ROUTES, "window", lambda: None)
    assert _route_calls.remove("sample") is False
    assert calls == [("data", "sample"), ("scene", "sample"), ("controls", "sample")]

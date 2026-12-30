"""Check which routes and rings receive snapshots during route changes."""

from types import SimpleNamespace

import caliper
from caliper._ring import LOCK
from caliper._route_registry import RouteRegistry


def test_publication_keeps_route_order_and_excludes_synchronous_rings():
    registry = RouteRegistry()
    extra = SimpleNamespace(closed=False, sync=False, ring=object())
    window = SimpleNamespace(closed=False, sync=True, ring=object())
    with LOCK:
        registry.add(extra)
        before = registry.current()
        registry.set_window(window)
        registry.set_session(object())
        session = registry.session()
        assert session.ring.on_pending == registry.publisher().kick
        assert before == (extra,)
        assert registry.current() == (session, window, extra)
        assert registry.publisher().rings == [session.ring, extra.ring]
        registry.clear_window()
        assert registry.window() is None
        registry.set_window(window)
        registry.set_auto_tried(True)
        assert registry.auto_tried()
        assert registry.release() == (window, session, [extra])
        assert not registry.auto_tried()
        assert registry.current() == ()
        assert registry.publisher().rings == []
        assert registry.session() is registry.window() is None
    session.close()


def test_end_of_an_old_server_keeps_the_new_listener_and_tap():
    registry = RouteRegistry()
    first, second = [SimpleNamespace(ring=SimpleNamespace(tap=object())) for _ in range(2)]
    with LOCK:
        for server in (first, second):
            server._route = SimpleNamespace(closed=False, sync=False, ring=server.ring)
            registry.admit(server._route)
            registry.set_server(server)
            assert registry.server() is server
            assert registry.series_tap() is server.ring.tap
        registry.stop_admission(first)
        registry.forget_server(first)
        assert registry.current() == (second._route,)
        assert registry.series_tap() is second.ring.tap
        assert registry.server() is second
        registry.stop_admission(second)
        assert registry.current() == ()
        assert registry.series_tap() is None
        assert registry.server() is second
        registry.forget_server(second)
        assert registry.server() is None


def test_automatic_session_records_the_attempt_until_release(monkeypatch):
    registry = RouteRegistry()
    monkeypatch.setattr(caliper, "session", lambda: None)
    assert registry.auto_routes() == ()
    assert registry.auto_tried()
    with LOCK:
        registry.release()
    assert not registry.auto_tried()

"""Check the frame time that a window uses for synchronous updates."""

from types import SimpleNamespace

from caliper import _window_calls
from caliper._inproc import Window


def test_explicit_frame_sets_the_window_time_before_render(monkeypatch):
    window = object.__new__(Window)
    window._closed = False
    window.offscreen = True
    window.core = SimpleNamespace(frame=lambda: window._last_frame)
    monkeypatch.setattr(_window_calls._ROUTES, "window", lambda: window)
    monkeypatch.setattr(_window_calls, "time", SimpleNamespace(perf_counter=lambda: 42.0))
    assert _window_calls.frame() == 42.0

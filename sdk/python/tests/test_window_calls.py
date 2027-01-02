"""Check the public calls that operate on an in-process window."""

import threading
from types import SimpleNamespace

import caliper
from caliper import _inproc, _window_calls
from caliper._inproc import Window


def test_run_help_describes_the_window_worker(monkeypatch):
    window = object.__new__(Window)
    window._closed = window.offscreen = False
    stopped = threading.Event()

    def run_event_loop(*args):
        stopped.wait()
        return False

    window.core = SimpleNamespace(run_event_loop=run_event_loop, stop_event_loop=stopped.set)
    monkeypatch.setattr(_window_calls._ROUTES, "window", lambda: window)
    worker = caliper.run(threading.current_thread)
    assert worker is not threading.main_thread() and worker.daemon
    assert worker.name in caliper.run.__doc__
    for owner in (_inproc, window.run):
        assert f"{caliper.__name__}.{caliper.run.__name__}" in owner.__doc__
        assert worker.name not in owner.__doc__


def test_explicit_frame_sets_the_window_time_before_render(monkeypatch):
    window = object.__new__(Window)
    window._closed = False
    window.offscreen = True
    window.core = SimpleNamespace(frame=lambda: window._last_frame)
    monkeypatch.setattr(_window_calls._ROUTES, "window", lambda: window)
    monkeypatch.setattr(_window_calls, "time", SimpleNamespace(perf_counter=lambda: 42.0))
    assert _window_calls.frame() == 42.0

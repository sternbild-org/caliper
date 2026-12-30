"""Check the order and number of series deliveries."""

from types import SimpleNamespace

from caliper import _stream_calls


def test_series_taps_once_before_it_appends_to_the_other_routes(monkeypatch):
    calls = []

    def tap(name, value):
        calls.append(("tap", name, value))
        return True

    def append(name, plan, now, interval):
        calls.append(("append", name, interval))
        return True

    transport = SimpleNamespace(attached=lambda: True)
    network = SimpleNamespace(transport=transport, taps_series=True)
    local = SimpleNamespace(transport=transport, sync=False, ring=SimpleNamespace(append=append, default_interval=0))
    monkeypatch.setattr(_stream_calls._ROUTES, "series_tap", lambda: tap)
    monkeypatch.setattr(_stream_calls._ROUTES, "current", lambda: (network, local))
    assert _stream_calls.series(3.0, "loss") is True
    assert calls == [("tap", "loss", 3.0), ("append", "loss", 0)]

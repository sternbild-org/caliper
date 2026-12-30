"""Check delivery to a network route after a local route skips a snapshot."""

from types import SimpleNamespace
from unittest.mock import Mock

import caliper
from caliper import _snapshot_dispatch as dispatch
from caliper._net_ring import NetRing


def _route(ring):
    return SimpleNamespace(ring=ring, sync=False, transport=SimpleNamespace(attached=lambda: True))


def _source():
    return SimpleNamespace(name="view", kind="heatmap", rate=None, library=False, options={},
                           sources={"x": SimpleNamespace(live=False)}, state=(0, None, "x"))


def _direct():
    return dispatch._dispatch("view", None, lambda *args: None, None, None, None, None, None)


def test_only_an_offered_source_reaches_the_network_after_a_missing_local_plan(monkeypatch):
    local = SimpleNamespace(default_interval=0, due=lambda *args: True)
    ring = NetRing()
    ring.due = ring.wants = lambda *args: True
    ring.take_call = Mock(return_value=True)
    ring.stamp_step = 12
    ring.note_untaken("view", "x", 11)
    monkeypatch.setattr(dispatch._ROUTES, "current", lambda: (_route(local), _route(ring)))
    monkeypatch.setattr(dispatch, "_dv_call_plan", lambda call: None)

    assert _direct() is False
    ring.take_call.assert_not_called()
    assert dispatch._dv_dispatch(_source(), "x") is True
    ring.take_call.assert_called_once()
    assert ring.untaken == {}
    assert ring.taken_steps == {("view", "x"): 12}


def test_only_an_offered_update_records_the_step_when_the_route_is_not_due(monkeypatch):
    ring = NetRing()
    ring.wants = lambda *args: True
    ring.due = lambda *args: False
    monkeypatch.setattr(dispatch._ROUTES, "current", lambda: (_route(ring),))
    monkeypatch.setattr(caliper, "_CTL", SimpleNamespace(n=14))

    assert _direct() is False
    assert ring.untaken == {}
    assert dispatch._dv_dispatch(_source(), "x") is False
    assert ring.untaken == {("view", "x"): 14}

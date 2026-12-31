"""Check the update marks for attached and detached routes."""

from types import SimpleNamespace

import pytest

from caliper import _data_view_calls as calls
from caliper import _dataview, _programs


@pytest.mark.parametrize("attached", [False, True])
def test_update_marks_only_stored_tensor_sources(monkeypatch, attached):
    sources = [SimpleNamespace(name="tensor", get=object(), live=False),
               SimpleNamespace(name="callable", get=object(), live=True),
               SimpleNamespace(name="absent", get=None, live=False)]
    entry = _dataview._Entry("view", "heatmap", sources, {}, None, {}, None)
    route = SimpleNamespace(transport=SimpleNamespace(attached=lambda: attached), ring=object())
    monkeypatch.setattr(_dataview.REGISTRY, "get", lambda name: entry)
    monkeypatch.setattr(_programs, "note_update", lambda names: None)
    monkeypatch.setattr(calls._ROUTES, "current", lambda: (route,))
    monkeypatch.setattr(calls, "_dv_dispatch", lambda view, source: True)

    assert calls.update("view") is attached
    assert entry.updated == {"tensor"}

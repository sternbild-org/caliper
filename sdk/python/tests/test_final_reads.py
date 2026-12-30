"""Check step records across a final read at a hold."""

from types import SimpleNamespace

import caliper
from caliper import _final_reads
from caliper._net_ring import NetRing


def test_final_read_uses_the_last_update_and_removes_its_new_record(monkeypatch):
    ring = NetRing()
    ring.selects = lambda name, source: True
    ring.note_untaken("view", "x", 3)
    ring.note_untaken("other", "y", 2)
    entry = SimpleNamespace(name="view", library=False, updated={"x"},
                            sources={"x": SimpleNamespace(get=object(), live=False)})
    monkeypatch.setattr(caliper, "_CTL", SimpleNamespace(n=8))
    monkeypatch.setattr(_final_reads._ROUTES, "current", lambda: (SimpleNamespace(ring=ring),))
    monkeypatch.setattr(_final_reads._dataview.REGISTRY, "fetchable", lambda: [entry])
    reads = []

    def dispatch(view, source):
        reads.append((view.name, source, ring._immediate.step, dict(ring.untaken)))
        ring.note_untaken(view.name, source, 8)

    monkeypatch.setattr(_final_reads, "_dv_dispatch", dispatch)
    _final_reads._send_final_reads()
    assert reads == [("view", "x", 3, {})]
    assert ring.untaken == {}

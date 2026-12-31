"""Read selected sources at their last step before a run pauses or ends."""

from __future__ import annotations

import warnings

import caliper
from caliper import _dataview
from caliper._ring import LOCK
from caliper._route_registry import ROUTES as _ROUTES
from caliper._snapshot_dispatch import _dv_dispatch


def _send_final_reads() -> None:
    """Rule G2, when a run pauses, finishes or stops: each network route reads once each offered
    source that a subscription selects and that the viewer does not hold at the step it belongs to,
    through the same reduction as a pass, and sends it with that step before the run announces its
    state. A tensor source that the script updates with ``caliper.update`` belongs to the step of
    its last update, and goes out when no pass took that update. A callable source, a tensor source
    without updates and the weights of ``watch`` are live state, which belongs to the run's last
    completed step. A value that the script
    passes to a view call cannot be read again: it keeps the step of its newest frame. A read that
    fails is skipped with a warning, and nothing raises into the script."""
    last = caliper._CTL.n
    entries = _dataview.REGISTRY.fetchable()
    for r in list(_ROUTES.current()):
        ring = r.ring
        untaken = getattr(ring, "untaken", None)
        if untaken is None:
            continue
        with LOCK:                              # the snapshot of what to send
            records, taken = ring.final_read_records()
        reads = []
        for e in entries:
            for src, s in list(e.sources.items()):
                if s.get is None or not ring.selects(e.name, src):
                    continue
                if src in e.updated and not e.library and not s.live:
                    step = records.get((e.name, src))
                    if step is None:
                        continue                # a pass took its last update
                else:
                    step = last
                    got = taken.get((e.name, src))
                    if got is not None and step is not None and got >= step:
                        continue                # the viewer holds the last step
                reads.append((step if step is not None else -1, e, src))
        for step, e, src in sorted(reads, key=lambda read: read[0]):
            try:
                with ring.immediate_publish(step=None if step < 0 else step):
                    _dv_dispatch(e, src)
            except Exception as ex:             # noqa: BLE001 - the other sources still go out
                warnings.warn(f"caliper: source {src!r} of view {e.name!r} could not be read when "
                              f"the run held: {ex!r}", RuntimeWarning, stacklevel=2)
        with LOCK:
            for _, e, src in reads:             # a read at the hold leaves no record behind
                ring.clear_untaken(e.name, src)

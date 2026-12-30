"""Dispatch direct calls and offered sources to the active snapshot routes."""

from __future__ import annotations

import threading
import time
from dataclasses import dataclass

import caliper
from caliper import _dataview
from caliper._ring import (
    KIND_HEATMAP,
    KIND_HISTOGRAM,
    KIND_IMAGE,
    KIND_POINTS,
    KIND_SERIES,
    LOCK,
    rate_interval,
)
from caliper._route_registry import ROUTES as _ROUTES

_KIND_NAMES = {KIND_HEATMAP: "heatmap", KIND_IMAGE: "image", KIND_POINTS: "points",
               KIND_SERIES: "series", KIND_HISTOGRAM: "histogram"}

_MAIN_IDENT = threading.main_thread().ident


@dataclass
class ShowStats:
    """The result of a view call in the synchronous offscreen mode, always truthy.

    Attributes:
        name (str): The view id.
        kind (str): The kind of the view, such as `"heatmap"`.
        path (str): The renderer path, such as `"compute-imported"`.
        imported (bool): `True` when the core read the slot buffer in place.
        total_ms (float): The time of the call in milliseconds.
    """
    name: str
    kind: str
    path: str          # renderer path: "compute-imported" / "blit-imported" / "points-imported" ...
    imported: bool     # True = the core read the slot's MTLBuffer in place
    total_ms: float

    def __bool__(self) -> bool:
        return True


def _sync_result(w, name: str, kind: int, t0: float):
    path, imported = "", False
    try:
        if kind in (KIND_HEATMAP, KIND_IMAGE) and not w.core.heatmap_live_apply:
            info = w.core.view_info(name)
        else:
            info = w.core.live_view_info(name)
        path, imported = info["path"], bool(info["imported"])
    except RuntimeError:
        pass
    return ShowStats(name, _KIND_NAMES.get(kind, "?"), path, imported,
                     (time.perf_counter() - t0) * 1e3)


def _after(w) -> None:
    """Main-thread window pump (60 Hz) when a window is open outside run()."""
    if w is not None and threading.get_ident() == _MAIN_IDENT and w.pump_due():
        w.pump()


def _route_attached(r, name: str | None = None) -> bool:
    """Whether route ``r`` can accept a call for view ``name``.

    A serving route whose cadence gate is closed returns False from ``transport.attached()`` to
    skip already-registered views between passes. A view name not yet in ``ring.views`` still
    passes through while a viewer is connected so its offer reaches ``VIEWS``."""
    if r.transport.attached():
        return True
    if name is None:
        return False
    ring = r.ring
    return getattr(r.transport, "n_attached", 0) > 0 and hasattr(ring, "views") and name not in ring.views


def _untaken(r, name: str, source) -> None:
    """Route ``r`` took no snapshot of a ``caliper.update`` call of source ``source`` of offered view
    ``name``. The network ring keeps the step of that call, one number for each view and source,
    which a held run needs (rule G2, ``_send_final_reads``). Nothing else is kept: no tensor, no
    clone and no getter call."""
    untaken = getattr(r.ring, "untaken", None)
    if untaken is not None:
        r.ring.note_untaken(name, source, caliper._CTL.n)


def _took(r, name: str, source) -> None:
    """Route ``r`` took a snapshot of source ``source`` of view ``name`` read through its getter: the
    network ring forgets the skipped update and keeps the step of the snapshot."""
    ring = r.ring
    untaken = getattr(ring, "untaken", None)
    if untaken is not None:
        ring.note_taken(name, source)


def _dv_call_plan(call):
    return _dataview.REGISTRY.default_plan(call)


def _dispatch(name, rate, make, a, b, c, d, e, *, named=False):
    """Offer one snapshot to every attached route (the module lock held)."""
    now = time.perf_counter()
    taken = False
    sync = None
    args = (a, b, c, d, e)
    with LOCK:
        call = plan = None
        for r in _ROUTES.current():
            if not _route_attached(r, name):
                continue
            ring = r.ring
            iv = ring.default_interval if rate is None else rate_interval(rate)
            if not ring.due(name, iv, now):
                continue
            device = r.transport._stream_source_device(a) if r is _ROUTES.session() else None
            if device is not None and not r.transport._supports_stream(device):
                continue
            if named and call is None:
                call = make(*args)
            if device is not None:
                ok = (ring._take_stream(name, device, now, _dv_call_plan, (call,)) if named
                      else ring._take_stream(name, device, now, make, args))
            else:
                if plan is None:
                    plan = _dv_call_plan(call) if named else make(*args)
                    if plan is None:
                        break
                take_call = getattr(ring, "take_call", None)   # serve() also wants the original call
                ok = (take_call(name, plan, now, args) if take_call is not None
                      else ring.take(name, plan, now))
            if ok:
                taken = True
                if r.sync:
                    sync = r
        if sync is not None:
            sync.complete(name)
            res = _sync_result(sync, name, plan.kind, now)
    _after(_ROUTES.window())
    return res if sync is not None else taken


def _dv_dispatch(entry, source, tensor=None):
    """Offer source ``source`` of registry view ``entry`` (offer(), watch's
    groups) to every attached route that is due and needs it: the window and
    the session draw the view's default data view, so only its source; a
    server needs the sources its subscriptions select (``ring.wants``). The
    tensor of a registered source is fetched only when a route needs it."""
    now = time.perf_counter()
    taken = False
    sync = None
    name = entry.name
    src_obj = entry.sources.get(source)
    # an offered tensor source, read for caliper.update (a callable source is live state)
    update_call = tensor is None and not entry.library and not (src_obj is not None and src_obj.live)
    with LOCK:
        call = plan = net = None
        for r in _ROUTES.current():
            if not _route_attached(r, name):
                if update_call:
                    _untaken(r, name, source)
                continue
            ring = r.ring
            take_call = getattr(ring, "take_call", None)
            if take_call is None:
                if entry.state[2] != source:
                    continue
            elif not ring.wants(name, source):
                continue
            iv = ring.default_interval if entry.rate is None else rate_interval(entry.rate)
            if not ring.due(name, iv, now):
                if update_call:
                    _untaken(r, name, source)
                continue
            if call is None:
                call = _dataview.DataCall(entry, source, tensor, entry.options)
            device = r.transport._stream_source_device(call.original()) if r is _ROUTES.session() else None
            if device is not None:
                ok = r.transport._supports_stream(device) and ring._take_stream(
                    name, device, now, _dv_call_plan, (call,))
            elif take_call is None:
                if plan is None:
                    plan = _dv_call_plan(call)
                    if plan is None:
                        continue
                ok = ring.take(name, plan, now)
            else:
                if net is None:
                    net = plan if plan is not None else _dataview.net_plan(call)
                ok = take_call(name, net, now, None)
            if ok:
                taken = True
                if tensor is None:
                    _took(r, name, source)
                if r.sync:
                    sync = r
            elif update_call:
                _untaken(r, name, source)
        if sync is not None:
            sync.complete(name)
            res = _sync_result(sync, name, plan.kind, now)
    _after(_ROUTES.window())
    return res if sync is not None else taken

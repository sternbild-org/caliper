"""Offer, update and select data views for active routes."""

from __future__ import annotations

import time

import caliper
from caliper import _dataview
from caliper._convert import CMAPS, _given_on, check_range, cmap_index
from caliper._ring import KIND_HEATMAP, KIND_HISTOGRAM, KIND_IMAGE, KIND_POINTS, LOCK
from caliper._route_registry import ROUTES as _ROUTES
from caliper._snapshot_dispatch import (
    _dv_call_plan,
    _dv_dispatch,
    _route_attached,
    _untaken,
)

_CMAP_FAST = dict(CMAPS)
_DV_KINDS = {"heatmap": KIND_HEATMAP, "image": KIND_IMAGE, "points": KIND_POINTS,
             "histogram": KIND_HISTOGRAM}

_DV_OPTIONS = {"heatmap": ("cmap", "vmin", "vmax"), "image": (),
               "points": ("labels", "classes", "cmap", "vmin", "vmax"), "histogram": ("bins",)}


def _name_ok(name) -> None:
    if not isinstance(name, str) or not name or "##" in name:
        raise ValueError(f"invalid view name {name!r} (non-empty str, no '##')")


def _cmap(cmap) -> int:
    cm = _CMAP_FAST.get(cmap) if cmap.__class__ is str else None
    return cmap_index(cmap) if cm is None else cm


def offer(name: str, sources, kind: str = "heatmap", dims=None, *, data_view=None, rate=None,
          items=None, **options):
    """Register view `name` with several sources, for tensors that no view call shows.

    Examples are attention maps or the output of a layer on a fixed probe batch. Use it also for a
    view that must be current when the run pauses. A viewer, or
    [`set_data_view`][caliper.set_data_view], picks one source and a data view of it. The view takes
    snapshots when the training loop calls [`update`][caliper.update]. A later `offer()` of the same
    name replaces the view.

    A tensor is read at each snapshot, so a tensor updated in place, such as a parameter, stays
    current. A callable runs under `torch.no_grad()`, once at the call to learn the shape and then
    only when a route needs that source and a snapshot is due.

    Args:
        name (str): View id.
        sources (torch.Tensor | Callable[[], object] | dict): Maps source names to tensors or to
            callables that return the current tensor or `None`. A single tensor or callable is one
            source named `name`.
        kind (str): `"heatmap"`, `"image"`, `"points"` or `"histogram"`. A series has no sources.
        dims (Sequence[str] | dict | None): One tuple of dimension names for every source, or a dict
            of tuples per source. The default is `dim0`, `dim1`, ... An image source has one more
            dimension, RGB(A), and a points source a last one with 2 or 3 coordinates. Neither is
            named.
        data_view (dict | None): The default data view of the view.
        rate (float | None): Snapshots per second for this view ([Rate Limit][rate-limit]).
        items (str | dict | None): The item space of the item axis (the first dimension of a heatmap
            or image, or the point dimension), as a name or as `{dim: space}`, for linked selection.
            See [`items`][caliper.items].
        **options (object): The arguments of the matching call: `cmap`, `vmin` and `vmax`
            (heatmap, points), `labels` (a tensor or a callable, along the kept dimension) and
            `classes` (points), and `bins` (histogram).

    Returns:
        dict | None: The default data view, resolved, or `None` while the default source has no
            tensor.

    Raises:
        TypeError: When an option is unknown for `kind`.
        ValueError: When `kind` is unknown or is a series, or when an option value is invalid.
        DataViewError: When `data_view` does not fit the sources.
    """
    _name_ok(name)
    kind = _dataview._kind(kind)
    if kind == "series":
        raise ValueError("a series view has no sources; use caliper.series")
    if items is not None:
        caliper._CTL.view_items_call(name, kind, items)
    opts = _dv_options(kind, options)
    entry = _dataview.REGISTRY.offer_view(name, sources, kind, dims, default=data_view, rate=rate,
                                          options=opts)
    for r in _ROUTES.current():
        _list_offered(r.ring, [entry])
    return _dataview.REGISTRY.resolved(name)


def _list_offered(ring, entries) -> None:
    """List offered views on the network route's ring (``ring``) before their first update, both
    for an ``offer()`` after ``serve()`` and, from ``serve()``, for one before it: a viewer then
    sees them in VIEWS and subscribes before the script's first ``update()``, so that the first
    update takes the run's first frame. The offer comes from the registry, with no device work."""
    register_offer = getattr(ring, "register_offer", None)
    if register_offer is None:
        return
    now = time.perf_counter()
    with LOCK:
        for e in entries:
            source = e.sources.get(e.state[2])
            if source is None or source.get is None:
                continue
            call = _dataview.DataCall(e, source.name, None, e.options)
            register_offer(e.name, _dataview.net_plan(call), now)


def update(name: str | None = None):
    """Take a snapshot of every offered view that is due, and of the `weights` of `watch()`.

    With `name`, the call takes a snapshot of that view only. It takes each snapshot of the source
    that each route needs: the one of the default data view for the window and the session, and the
    ones of the subscriptions for a server. Call it in the training loop.

    After `update`, the content of a tensor source belongs to the step of the call until the next
    `update`, so a script that calls `update` writes that tensor only there. A callable source
    gives the current state, so in a paused or ended run it goes out with the last step.

    Args:
        name (str | None): The view to update. `None` updates every view that is due.

    Returns:
        bool | ShowStats: As for [`show`][caliper.show]. For every view, `True` if any took a
            snapshot.

    Raises:
        ValueError: When `name` was not offered.
    """
    entries = None
    if name is not None:
        e = _dataview.REGISTRY.get(name)
        if e is None:
            raise ValueError(f"no view {name!r} was offered")
        entries = [e]
    caliper._programs.note_update([e.name for e in entries or _dataview.REGISTRY.fetchable() if not e.library])
    for r in _ROUTES.current() or _ROUTES.auto_routes():
        if _route_attached(r, name) or (
            name is None and getattr(r.transport, "n_attached", 0) > 0
            and hasattr(r.ring, "views")
            and any(e.name not in r.ring.views for e in _dataview.REGISTRY.fetchable())
        ):
            break
    else:
        for e in entries or _dataview.REGISTRY.fetchable():
            if e.library:
                continue
            for src, s in list(e.sources.items()):
                if s.get is not None and not s.live:
                    e.mark_updated(src)
                    for r in _ROUTES.current():
                        _untaken(r, e.name, src)
        return False
    taken = False
    for e in entries or _dataview.REGISTRY.fetchable():
        if not e.library:
            e.mark_updated_sources()
        for src, s in list(e.sources.items()):
            if s.get is not None:
                got = _dv_dispatch(e, src)
                if name is not None and got.__class__ is not bool:
                    return got                       # a ShowStats in the offscreen mode
                taken = bool(got) or taken
    return taken


def data_view(name: str):
    """Return the default data view of view `name`, resolved.

    Args:
        name (str): View id.

    Returns:
        dict | None: A dict with `source`, `index`, `reduce` and `budget`, and `tile` when the
            heatmap tiles. `None` when the view offers no data views or has no data yet.
    """
    return _dataview.REGISTRY.resolved(name)


def set_data_view(name: str, request=None):
    """Set the default data view of view `name`, from any thread.

    The next snapshot uses it, and the next VIEWS message carries it. A subscription with its own
    data view keeps it. The fields of `request` replace the fields of the current default as a
    whole (`budget` key by key), and the other fields stay, so `{}` changes nothing. A request for
    a view that does not exist yet, or has no data yet, is kept and checked at its first snapshot.
    See [Data Views](data-view-calls.md#data-views) for the fields.

    Args:
        name (str): View id.
        request (dict | str | None): A dict, or its JSON text, with any of `source`, `index`,
            `reduce`, `tile` and `budget`. `None` returns to the default that the view was
            registered with.

    Returns:
        dict | None: The resolved data view, or `None` when the view does not exist yet or has no
            data yet.

    Raises:
        DataViewError: When the request does not fit the view. The view keeps the data view it had.
    """
    return _dataview.REGISTRY.request(name, request)


def _dv_options(kind, options):
    allowed = _DV_OPTIONS[kind]
    for k in options:
        if k not in allowed:
            raise TypeError(f"offer(kind={kind!r}) got an unexpected option {k!r}")
    o = dict(options)
    if kind in ("heatmap", "points"):
        o["cmap"] = _cmap(o.get("cmap", "viridis"))
    if o.get("vmin") is not None or o.get("vmax") is not None:
        check_range(o.get("vmin"), o.get("vmax"))
    if "bins" in o and not 1 <= int(o["bins"]) <= 1 << 16:
        raise ValueError("histogram: bins must be in [1, 65536]")
    return o


def _dv_show_call(t, cm, vmin, vmax, extra):
    raw, name, dims, dv = extra
    e, x = _dataview.REGISTRY.for_call(name, "show", dims, dv, t)
    return _dataview.DataCall(e, name, x, {"cmap": cm, "vmin": vmin, "vmax": vmax, "raw": raw})


def _dv_points_call(z, labels, classes, cm, extra):
    vmin, vmax, name, dims, dv = extra
    e, x = _dataview.REGISTRY.for_call(name, "points", dims, dv, z)
    return _dataview.DataCall(e, name, x, {"labels": labels, "classes": classes,
                                         "cmap": cm, "vmin": vmin, "vmax": vmax,
                                         "source_device": _given_on(z)})


def _dv_points_plan(z, labels, classes, cm, extra):
    return _dv_call_plan(_dv_points_call(z, labels, classes, cm, extra))


def _dv_hist_call(t, bins, name, dims, dv):
    e, x = _dataview.REGISTRY.for_call(name, "histogram", dims, dv, t)
    return _dataview.DataCall(e, name, x, {"bins": bins})


def _dv_hook(entry, source, t):
    """watch's hooks: ``t`` (None: fetch it) is source ``source`` of the grouped
    view ``entry``. A source no route needs records its shape (metadata) and
    returns; nothing happens while nothing is attached."""
    for r in _ROUTES.current():
        if _route_attached(r, entry.name):
            break
    else:
        return False
    if t is not None:
        _dataview.REGISTRY.observe(entry, source, t)
    return _dv_dispatch(entry, source, t)

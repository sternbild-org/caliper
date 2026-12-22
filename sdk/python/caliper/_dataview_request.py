"""Resolve a data view request against a source offer without device access.

Callers own the input. Each call returns its own result or raises DataViewError.
"""
from __future__ import annotations

from . import _limits_gen as _limits

import json
import math
from dataclasses import dataclass

# The values of the wire protocol (caliper/live_net.h).
KINDS = {"heatmap": 1, "image": 2, "points": 3, "series": 4, "histogram": 5}
KIND_NAMES = {v: k for k, v in KINDS.items()}
REDUCE_OPS = ("mean", "sum", "max", "min", "norm")
POOL_OPS = ("mean", "max", "min")
DEFAULT_MAX_EXTENT = _limits.WIRE_DEFAULT_MAX_EXTENT
LIMIT_MAX_EXTENT = _limits.WIRE_LIMIT_MAX_EXTENT
DEFAULT_MAX_POINTS = _limits.WIRE_DEFAULT_MAX_POINTS
LIMIT_MAX_POINTS = _limits.WIRE_LIMIT_MAX_POINTS
SERIES_RETAIN_MIN = _limits.WIRE_SERIES_RETAIN_MIN
NAME_MAX = _limits.WIRE_NAME_MAX                      # bytes of a view, source or dim name
MAX_SOURCES = _limits.WIRE_MAX_SOURCES
MAX_DIMS = _limits.WIRE_MAX_DIMS
DTYPES = ("f32", "f16", "bf16", "f64", "i64", "i32", "i16", "i8", "u8", "bool")

REQUEST_BYTES_LIMIT = _limits.PY_DATAVIEW_REQUEST_BYTES    # JSON text of one request given to parse_request
_MEMBERS = ("source", "index", "reduce", "tile")


class DataViewError(ValueError):
    """A `ValueError` for a data view that breaks a rule.

    The error is the `bad_data_view` of the wire protocol. Its message is plain text that names the
    broken rule and is fit to send to a viewer. The view keeps the data view it had.
    """


# ---------------------------------------------------------------------------
# requests
# ---------------------------------------------------------------------------
def _is_int(v) -> bool:
    return isinstance(v, int) and not isinstance(v, bool)


def _say(v) -> str:
    """A short rendering of a value from a request, for an error message."""
    if isinstance(v, str):
        return json.dumps(v if len(v) <= 40 else v[:37] + "...")
    if v is None or isinstance(v, bool):
        return json.dumps(v)
    if isinstance(v, int):
        return str(v) if -10 ** 18 < v < 10 ** 18 else "a very large integer"
    if isinstance(v, float):
        return repr(v) if math.isfinite(v) else "a non-finite number"
    if isinstance(v, dict):
        return "an object"
    if isinstance(v, (list, tuple)):
        if len(v) <= 3 and all(x is None or _is_int(x) for x in v):
            return "[" + ", ".join("null" if x is None else _say(x) for x in v) + "]"
        return "a list"
    return "a value of type " + type(v).__name__


def _names(seq, limit: int = 8) -> str:
    seq = list(seq)
    s = ", ".join(_say(x) for x in seq[:limit])
    if len(seq) > limit:
        s += f" and {len(seq) - limit} more"
    return s or "none"


def _check_name(v, what: str) -> str:
    """A view, source or dim name given by Python code: 1 to 63 bytes."""
    if not isinstance(v, str) or not 0 < len(v.encode("utf-8", "surrogatepass")) <= NAME_MAX:
        raise ValueError(f"invalid {what} {v!r} (a str of 1 to {NAME_MAX} bytes)")
    return v


def parse_request(request) -> dict:
    """The members a data view request names (``source``, ``index``,
    ``reduce``, ``tile``, ``budget``), as given; unknown members, such as a
    newer protocol's, are ignored. ``request`` is a dict, its JSON text (str or
    bytes, at most REQUEST_BYTES_LIMIT) or None (the default). Raises
    DataViewError when it is not an object."""
    if request is None:
        return {}
    if isinstance(request, (bytes, bytearray, memoryview)):
        if len(request) > REQUEST_BYTES_LIMIT:
            raise DataViewError(f"a data view is limited to {REQUEST_BYTES_LIMIT} bytes")
        try:
            request = bytes(request).decode("utf-8")
        except UnicodeDecodeError:
            raise DataViewError("a data view must be UTF-8 JSON") from None
    if isinstance(request, str):
        if len(request) > REQUEST_BYTES_LIMIT:
            raise DataViewError(f"a data view is limited to {REQUEST_BYTES_LIMIT} bytes")
        try:
            request = json.loads(request)
        except (ValueError, RecursionError):
            raise DataViewError("a data view must be valid JSON") from None
    if not isinstance(request, dict):
        raise DataViewError(f"a data view is a JSON object, not {_say(request)}")
    out = {k: request[k] for k in _MEMBERS if k in request}
    budget = request.get("budget")
    if budget is not None:
        if not isinstance(budget, dict):
            raise DataViewError("budget must be an object")
        out["budget"] = budget
    return out


def _kind(kind) -> str:
    if _is_int(kind) and kind in KIND_NAMES:
        return KIND_NAMES[kind]
    if isinstance(kind, str) and kind in KINDS:
        return kind
    raise ValueError(f"unknown view kind {kind!r}; expected one of {tuple(KINDS)}")


# ---------------------------------------------------------------------------
# offers
# ---------------------------------------------------------------------------
_DTYPE_NAMES: dict | None = None


def dtype_name(dtype) -> str | None:
    """The protocol's name of a torch dtype ("f32", "bf16", "u8", ...), or None."""
    global _DTYPE_NAMES
    if _DTYPE_NAMES is None:
        import torch
        _DTYPE_NAMES = {torch.float32: "f32", torch.float16: "f16", torch.bfloat16: "bf16",
                        torch.float64: "f64", torch.int64: "i64", torch.int32: "i32",
                        torch.int16: "i16", torch.int8: "i8", torch.uint8: "u8",
                        torch.bool: "bool"}
    return _DTYPE_NAMES.get(dtype)


@dataclass(frozen=True)
class SourceSpec:
    """One source of an offer: its dims, their sizes and its dtype (or None)."""
    name: str
    dims: tuple
    sizes: tuple
    dtype: str | None = None

    def to_json(self) -> dict:
        d = {"name": self.name,
             "dims": [{"name": n, "size": s} for n, s in zip(self.dims, self.sizes)]}
        if self.dtype is not None:
            d["dtype"] = self.dtype
        return d


@dataclass(frozen=True)
class Offer:
    """A view as a viewer sees it: its kind, its sources (those that have a
    tensor) and its default data view (None: ``{}``)."""
    kind: str = "heatmap"
    sources: tuple = ()
    default: dict | None = None
    name: str = ""

    def source(self, name) -> SourceSpec | None:
        for s in self.sources:
            if s.name == name:
                return s
        return None

    def to_json(self) -> dict:
        """The view object of a VIEWS message, without its ``id``."""
        d = {"name": self.name, "kind": KINDS[self.kind],
             "sources": [s.to_json() for s in self.sources]}
        if self.default is not None:
            d["default"] = self.default
        return d

    @classmethod
    def from_json(cls, view) -> "Offer":
        """An Offer from a view object as in a VIEWS message."""
        if not isinstance(view, dict):
            raise DataViewError("a view is a JSON object")
        try:
            kind = _kind(view.get("kind"))
            specs = tuple(SourceSpec(s["name"], tuple(d["name"] for d in s["dims"]),
                                     tuple(int(d["size"]) for d in s["dims"]), s.get("dtype"))
                          for s in view.get("sources") or ())
        except (KeyError, TypeError, ValueError) as e:
            raise DataViewError(f"malformed view object ({type(e).__name__})") from None
        default = view.get("default")
        return cls(kind, specs, default if isinstance(default, dict) else None,
                   str(view.get("name", "")))


# ---------------------------------------------------------------------------
# resolution
# ---------------------------------------------------------------------------
def resolve(offer, request=None, kind=None, *, retain: int = SERIES_RETAIN_MIN) -> dict:
    """Resolve ``request`` (a dict, its JSON text, or None for ``{}``) against
    ``offer`` (an :class:`Offer` or a view object as in VIEWS): the request with
    every default filled in, ``{"source", "index", "reduce", "budget"}`` plus
    ``"tile"`` for a tiled heatmap (a series: ``{"budget": {"max_backfill"}}``,
    with ``retain`` the producer's retention). ``kind`` overrides the offer's.
    Raises DataViewError (``bad_data_view``) naming the broken rule."""
    off = offer if isinstance(offer, Offer) else Offer.from_json(offer)
    return _resolve(off, parse_request(request), off.kind if kind is None else _kind(kind),
                    retain)


def _budget_int(budget: dict, key: str, default: int, limit: int) -> int:
    v = budget.get(key)
    if v is None:
        return default
    if not _is_int(v) or v < 1:
        raise DataViewError(f"budget {key} must be a positive integer, not {_say(v)}")
    return min(v, limit)


def _resolve(off: Offer, req: dict, kind: str, retain: int = SERIES_RETAIN_MIN) -> dict:
    default = off.default or {}
    dv = {}
    for key in _MEMBERS:
        if key in req:
            dv[key] = req[key]
        elif key in default:
            dv[key] = default[key]
    budget = dict(default.get("budget") or {})
    budget.update(req.get("budget") or {})
    if kind == "series":
        for key in ("index", "reduce", "tile"):
            if dv.get(key):
                raise DataViewError(f"a series takes no {key}")
        mb = budget.get("max_backfill")
        if mb is not None and (not _is_int(mb) or mb < 0):
            raise DataViewError(f"budget max_backfill must be an integer of 0 or more, not {_say(mb)}")
        return {"budget": {"max_backfill": retain if mb is None else min(mb, retain)}}
    if not off.sources:
        raise DataViewError("this view has no source with data yet")
    name = dv.get("source")
    if name is None:
        src = off.sources[0]
    else:
        src = off.source(name) if isinstance(name, str) else None
        if src is None:
            raise DataViewError(f"no source {_say(name)}; this view offers "
                                f"{_names(s.name for s in off.sources)}")
    sizes = dict(zip(src.dims, src.sizes))

    index = dv.get("index") or {}
    if not isinstance(index, dict):
        raise DataViewError("index must be an object that maps dims to an integer or a "
                            "[start, stop] or [start, stop, step] range")
    rindex = {}
    for dim, sel in index.items():
        if dim not in sizes:
            raise DataViewError(f"source {_say(src.name)} has no dim {_say(dim)}; its dims are "
                                f"{_names(src.dims)}")
        size = sizes[dim]
        if _is_int(sel):
            i = sel + size if sel < 0 else sel
            if not 0 <= i < size:
                raise DataViewError(f"index {_say(sel)} is out of range for {_say(dim)}, "
                                    f"which has {size} positions")
            rindex[dim] = i
        elif isinstance(sel, (list, tuple)) and len(sel) in (2, 3) and all(
                x is None or _is_int(x) for x in sel):
            start, stop = sel[0], sel[1]
            step = sel[2] if len(sel) == 3 and sel[2] is not None else 1
            if step < 1:
                raise DataViewError(f"the range of {_say(dim)} has step {_say(step)}; "
                                    "a step is at least 1")
            start = 0 if start is None else (start + size if start < 0 else start)
            stop = size if stop is None else (stop + size if stop < 0 else stop)
            start, stop = min(max(start, 0), size), min(max(stop, 0), size)
            if stop <= start:
                raise DataViewError(f"the range {_say(sel)} of {_say(dim)} selects nothing; "
                                    f"it has {size} positions")
            rindex[dim] = [start, stop, step]
        else:
            raise DataViewError(f"the index of {_say(dim)} must be an integer or a [start, stop] "
                                f"or [start, stop, step] range, not {_say(sel)}")

    reduce = dv.get("reduce") or {}
    if not isinstance(reduce, dict):
        raise DataViewError("reduce must be an object that maps dims to mean, sum, max, min "
                            "or norm")
    for dim, op in reduce.items():
        if dim not in sizes:
            raise DataViewError(f"source {_say(src.name)} has no dim {_say(dim)}; its dims are "
                                f"{_names(src.dims)}")
        if _is_int(rindex.get(dim)):
            raise DataViewError(f"{_say(dim)} is indexed with an integer, so it cannot be reduced")
        if op not in REDUCE_OPS:
            raise DataViewError(f"the reduction of {_say(dim)} must be mean, sum, max, min or "
                                f"norm, not {_say(op)}")

    kept = [d for d in src.dims if not _is_int(rindex.get(d)) and d not in reduce]
    tile = dv.get("tile")
    if tile is not None:
        if kind != "heatmap":
            raise DataViewError("only a heatmap can tile")
        if tile not in kept:
            raise DataViewError(f"the tile dim {_say(tile)} is not kept; the kept dims are "
                                f"{_names(kept)}")
    need = {"heatmap": 3 if tile is not None else 2, "image": 2, "points": 1}.get(kind)
    if need is not None and len(kept) != need:
        what = {"heatmap": "a heatmap keeps 2 dims (3 with tile)" if tile is None else
                "a tiled heatmap keeps 3 dims", "image": "an image keeps 2 dims",
                "points": "points keep 1 dim, the point dim"}[kind]
        raise DataViewError(f"{what}, and this data view keeps {len(kept)} ({_names(kept)}); "
                            "index or reduce the others")

    if kind in ("heatmap", "image"):
        rbudget = {"max_extent": _budget_int(budget, "max_extent", DEFAULT_MAX_EXTENT,
                                             LIMIT_MAX_EXTENT)}
        if kind == "heatmap":
            pool = budget.get("pool") or "mean"
            if pool not in POOL_OPS:
                raise DataViewError(f"budget pool must be mean, max or min, not {_say(pool)}")
            rbudget["pool"] = pool
    elif kind == "points":
        rbudget = {"max_points": _budget_int(budget, "max_points", DEFAULT_MAX_POINTS,
                                             LIMIT_MAX_POINTS)}
    else:
        rbudget = {}
    out = {"source": src.name, "index": rindex, "reduce": dict(reduce), "budget": rbudget}
    if tile is not None:
        out["tile"] = tile
    _layout(src, kind, out)                      # the payload must fit the hard limits
    if "max_extent" in rbudget:                  # and one frame (caliper/_wire_dataview.py)
        from ._wire_dataview import payload_frame_error
        err = payload_frame_error(kind, rbudget["max_extent"], lambda m: _layout(
            src, kind, dict(out, budget=dict(rbudget, max_extent=m)))["extent"])
        if err is not None:
            raise DataViewError(err)
    return out


def layout(offer, resolved) -> dict:
    """How a resolved data view's payload maps onto its source, as SNAPSHOT
    reports it: ``{"extent": [...], "axes": [...], "tile": {...} or None}``,
    each axis ``{"dim", "start", "step", "count", "size"}`` (see the module
    docstring for the window rule)."""
    off = offer if isinstance(offer, Offer) else Offer.from_json(offer)
    if off.kind in ("series", "histogram"):
        return {"extent": [], "axes": [], "tile": None}
    return _layout(off.source(resolved["source"]), off.kind, resolved)


def _layout(src: SourceSpec, kind: str, resolved: dict) -> dict:
    if kind in ("series", "histogram"):
        return {"extent": [], "axes": [], "tile": None}
    index, reduce, tile = resolved["index"], resolved["reduce"], resolved.get("tile")
    axes = {}
    for name, size in zip(src.dims, src.sizes):
        sel = index.get(name)
        if _is_int(sel) or name in reduce:
            continue
        start, stop, step = sel if sel is not None else (0, size, 1)
        axes[name] = {"dim": name, "start": start, "step": step,
                      "count": len(range(start, stop, step))}
    budget = resolved["budget"]
    if kind == "points":
        (a,) = axes.values()
        a["size"] = min(a["count"], budget["max_points"])
        return {"extent": [a["size"]], "axes": [a], "tile": None}
    ext = budget["max_extent"]
    if tile is not None:
        t = axes.pop(tile)
        t["size"] = t["count"]
        cols = math.isqrt(t["count"] - 1) + 1
        rows = -(-t["count"] // cols)
        r, c = axes.values()
        r["size"] = min(r["count"], max(1, ext // rows))
        c["size"] = min(c["count"], max(1, ext // cols))
        extent = [rows * r["size"], cols * c["size"]]
        if max(extent) > LIMIT_MAX_EXTENT:
            raise DataViewError(f"a mosaic of {extent[0]} by {extent[1]} exceeds "
                                f"{LIMIT_MAX_EXTENT}")
        return {"extent": extent, "axes": [t, r, c], "tile": {"dim": tile, "rows": rows,
                                                               "cols": cols}}
    r, c = axes.values()
    r["size"] = min(r["count"], ext)
    c["size"] = min(c["count"], ext)
    return {"extent": [r["size"], c["size"]], "axes": [r, c], "tile": None}

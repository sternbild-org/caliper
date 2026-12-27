"""Scene argument checks on host metadata."""
from __future__ import annotations

import math

from . import _device, _wire
from ._colors_gen import LIVE_COLORMAPS
from ._convert import check_range, cmap_index
from ._scene_state import SceneState, _interval

_CMAPS = dict(LIVE_COLORMAPS)
_TORCH = None
_FLOATS = None


def _torch():
    global _TORCH
    if _TORCH is None:
        import torch
        _TORCH = torch
    return _TORCH


def _not_built(call: str, what: str) -> NotImplementedError:
    """The error of an argument of the scene API that Caliper does not support."""
    return NotImplementedError(f"{call} is not supported ({what})")


def _check_name(name) -> None:
    if not isinstance(name, str) or not name or "##" in name or \
            len(name.encode("utf-8")) > _wire.NAME_MAX:
        raise ValueError(f"invalid scene name {name!r} (1 to {_wire.NAME_MAX} bytes, no '##')")


def _real(x) -> bool:
    return isinstance(x, (int, float)) and not isinstance(x, bool)


def _check_view_camera(vc, space: str):
    """The starting camera of a scene, as scenes.md defines it: an orbit dict
    of target, distance, azimuth and elevation (degrees), or the entity path
    of a camera. Returns the value as VIEWS carries it."""
    if isinstance(vc, str):
        if space != _wire.SPACE_3D:
            raise ValueError("a 2-D scene takes no view_camera: its fit frames it whole")
        if vc == "" or not _wire.entity_path_ok(vc):
            raise ValueError(f"view_camera {vc!r} is not the entity path of a camera")
        return vc
    if not isinstance(vc, dict):
        raise TypeError(f"view_camera must be a dict or an entity path, got {type(vc).__name__}")
    if space != _wire.SPACE_3D:
        raise ValueError("a 2-D scene takes no view_camera: its fit frames it whole")
    out = {}
    for key, v in vc.items():
        if key not in _wire.VIEW_CAMERA_KEYS:
            raise ValueError(f"unknown view_camera key {key!r}; the keys are "
                             f"{list(_wire.VIEW_CAMERA_KEYS)}")
        if key == "target":
            try:
                vals = list(v)
            except TypeError:
                raise TypeError(f"view_camera target must be 3 numbers, got {v!r}") from None
            if len(vals) != 3 or not all(_real(x) for x in vals):
                raise TypeError(f"view_camera target must be 3 numbers, got {v!r}")
            if not all(math.isfinite(x) for x in vals):
                raise ValueError(f"view_camera target must be finite, got {v!r}")
            out[key] = [float(x) for x in vals]
            continue
        if not _real(v):
            raise TypeError(f"view_camera {key} must be a number, got {v!r}")
        if not math.isfinite(v):
            raise ValueError(f"view_camera {key} must be finite, got {v!r}")
        if key == "distance" and not v > 0:
            raise ValueError(f"view_camera distance must be above 0, got {v!r}")
        if key == "elevation" and not -89 <= v <= 89:
            raise ValueError(f"view_camera elevation is from -89 to 89 degrees, got {v!r}")
        out[key] = float(v)
    return out


def _float_dtypes():
    global _FLOATS
    if _FLOATS is None:
        torch = _torch()
        _FLOATS = (torch.float32, torch.float16, torch.bfloat16, torch.float64)
    return _FLOATS


def _array(x, what: str, kind: str):
    """A tensor from ``x`` without touching a device's data: a tensor
    (detached), a numpy array or a nested sequence (host data). ``kind`` is
    "float", "int", "color" or "any": what the array must hold."""
    torch = _TORCH or _torch()
    if isinstance(x, torch.Tensor):
        t = x.detach() if x.requires_grad else x
    else:
        import numpy as np
        if isinstance(x, np.ndarray):
            t = torch.from_numpy(x) if x.dtype != np.float64 or kind != "float" else \
                torch.from_numpy(x.astype(np.float32))
        elif isinstance(x, (list, tuple)):
            try:
                t = torch.as_tensor(x, dtype=torch.float32 if kind == "float" else
                                    torch.int32 if kind == "int" else None, device=_device.HOST)
                if kind == "color" and not t.dtype.is_floating_point:
                    if t.numel() and (int(t.min()) < 0 or int(t.max()) > 255):
                        raise ValueError("integer colour components are 0 to 255")
                    t = t.to(torch.uint8)
                elif kind == "color":
                    t = t.to(torch.float32)
            except (TypeError, ValueError, RuntimeError) as e:
                raise TypeError(f"{what} must be a tensor, a numpy array or a sequence of "
                                f"numbers: {e}") from None
        else:
            raise TypeError(f"{what} must be a tensor, a numpy array or a sequence of numbers, "
                            f"got {type(x).__name__}")
    if kind == "float":
        if t.dtype not in _float_dtypes():
            raise ValueError(f"{what} must hold floats, got {t.dtype}")
    elif kind == "int" and (t.dtype.is_floating_point or t.dtype.is_complex or
                            t.dtype == torch.bool):
        raise ValueError(f"{what} must hold integers, got {t.dtype}")
    if not _device.of(t.device).host and not _device.queues_copies(t.device):
        t = t.to(_device.HOST)                      # no event marks the end of a queued copy
    return t


def _check_path(path) -> None:
    if not isinstance(path, str):
        raise TypeError(f"the entity path must be a str, got {type(path).__name__}")
    if not _wire.entity_path_ok(path):
        raise ValueError(f"invalid entity path {path!r}: 0 to {_wire.PATH_SEGMENTS_MAX} segments "
                         f"of [A-Za-z0-9_.-]{{1,63}} joined by '/', at most {_wire.PATH_MAX} "
                         "bytes, no '.' or '..'")


def _check_holds(st: SceneState, path: str, part: str) -> None:
    """What an entity can hold: a camera excludes primitives, the root holds no
    camera, a camera is never under another, and in a 3-D scene an image sits
    under a camera."""
    with st.lock:
        held = frozenset(st.kinds.get(path, ()))
        under_cam = st.under_camera(path)
    if part == _wire.PART_CAMERA:
        if path == "":
            raise ValueError("the root holds no camera: give the camera an entity path")
        if any(p != _wire.PART_CAMERA for p in held):
            raise ValueError(f"{path!r} holds primitives; an entity that holds a camera holds no "
                             "primitive, so put the camera beside them")
        if under_cam:
            raise ValueError(f"{path!r} lies under a camera, in its 2-D pixel space; a camera "
                             "cannot be placed there")
        return
    if _wire.PART_CAMERA in held:
        raise ValueError(f"{path!r} holds a camera; an entity that holds a camera holds no "
                         "primitive: log to a child, which lives in the camera's pixel space")
    if part == _wire.PART_IMAGE and st.dims == 3 and not under_cam:
        raise ValueError(f"an image in a 3-D scene sits under a camera, its place coming from the "
                         f"intrinsics; log a camera at a parent of {path!r} first")


def _check_rows(st: SceneState, path: str, x, what: str, limit: int, kind: str = "float"):
    """A required (N, D) array, D the dims of the entity's space."""
    d = st.dims_at(path)
    t = _array(x, what, kind)
    if t.ndim != 2 or t.shape[1] != d:
        where = "under a camera" if d == 2 and st.dims == 3 else f"in a {st.space} scene"
        raise ValueError(f"{what} must be (N, {d}) {where}, got {tuple(t.shape)}")
    if t.shape[0] > limit:
        raise ValueError(f"{t.shape[0]} {what}, more than {limit} in a batch")
    return t


def _one_colour(c):
    """One colour for every item: a tuple or list of 3 or 4 integers from 0
    to 255 or floats from 0 to 1, as [r, g, b, a] of 0..255."""
    if len(c) not in (3, 4) or not all(isinstance(x, (int, float)) and not isinstance(x, bool)
                                       for x in c):
        raise ValueError(f"one colour is 3 or 4 numbers, got {c!r}")
    if all(isinstance(x, int) for x in c):
        if not all(0 <= x <= 255 for x in c):
            raise ValueError(f"colour components are 0 to 255, got {c!r}")
        out = [int(x) for x in c]
    else:
        if not all(math.isfinite(x) and 0.0 <= x <= 1.0 for x in c):
            raise ValueError(f"float colour components are 0 to 1, got {c!r}")
        out = [int(float(x) * 255 + 0.5) for x in c]
    return out + [255] if len(out) == 3 else out


def _flat(colors) -> bool:
    """One colour for all: a flat tuple or list of numbers."""
    return isinstance(colors, (tuple, list)) and len(colors) > 0 and \
        not isinstance(colors[0], (tuple, list))


def _rows(x) -> int:
    return x.shape[0] if hasattr(x, "shape") and len(x.shape) else len(x)


def _check_colors(colors, values, rows_ok, what_rows):
    """(colour key, colors tensor, values tensor). ``rows_ok(n)`` says whether
    an array of n rows fits."""
    if colors is not None and values is not None:
        raise ValueError("colors and values together: an item's colour comes from one of them")
    torch = _TORCH or _torch()
    if colors is not None and _flat(colors):
        return _one_colour(colors), None, None
    ct = vt = None
    if colors is not None:
        ct = _array(colors, "colors", "color")
        if ct.ndim != 2 or ct.shape[1] not in (3, 4) or not rows_ok(ct.shape[0]):
            raise ValueError(f"colors must be ({what_rows}, 3) or ({what_rows}, 4), got "
                             f"{tuple(ct.shape)}")
        if ct.dtype != torch.uint8 and ct.dtype not in _float_dtypes():
            raise ValueError(f"colors must be uint8 or floats in [0, 1], got {ct.dtype}")
    if values is not None:
        vt = _array(values, "values", "float")
        if vt.ndim != 1 or not rows_ok(vt.shape[0]):
            raise ValueError(f"values must be ({what_rows},), got {tuple(vt.shape)}")
    return None, ct, vt


def _check_range_args(cmap, vmin, vmax):
    cm = _CMAPS.get(cmap) if cmap.__class__ is str else None
    if cm is None:
        cm = cmap_index(cmap)
    if vmin is not None or vmax is not None:
        for v in (vmin, vmax):
            if v is not None and (isinstance(v, bool) or not isinstance(v, (int, float))):
                raise TypeError(f"vmin/vmax must be numbers or None, got {v!r}")
        check_range(vmin, vmax)
    return cm


def _check_static_rate(static, rate):
    if not isinstance(static, bool):
        raise TypeError(f"static must be True or False, got {static!r}")
    return None if rate is None else _interval(rate)


def _check_static(static) -> None:
    if not isinstance(static, bool):
        raise TypeError(f"static must be True or False, got {static!r}")


def _check_width(width) -> float:
    if isinstance(width, bool) or not isinstance(width, (int, float)) or \
            not (math.isfinite(width) and width > 0):
        raise ValueError(f"width must be a number above 0 (pixels), got {width!r}")
    return float(width)


def _check_labels(labels, n: int):
    """One label for all items (a str) or one per item (a list of n str), at
    most MAX_LABELS of NAME_MAX bytes each. Returns the wire list."""
    if isinstance(labels, str):
        out = [labels]
    elif isinstance(labels, (list, tuple)) and all(isinstance(x, str) for x in labels):
        out = list(labels)
        if len(out) != n:
            raise ValueError(f"{len(out)} labels for {n} items: give one label (a str) for all "
                             "or one per item")
    else:
        raise TypeError(f"labels must be a str or a list of str, got {type(labels).__name__}")
    if len(out) > _wire.MAX_LABELS:
        raise ValueError(f"{len(out)} labels, more than {_wire.MAX_LABELS} in a batch")
    for x in out:
        if len(x.encode("utf-8")) > _wire.NAME_MAX:
            raise ValueError(f"a label is at most {_wire.NAME_MAX} bytes, got {x!r}")
    return out


def _check_opacity(opacity) -> float:
    if isinstance(opacity, bool) or not isinstance(opacity, (int, float)) or \
            not (math.isfinite(opacity) and 0 <= opacity <= 1):
        raise ValueError(f"opacity is a number from 0 to 1, got {opacity!r}")
    return float(opacity)


def _check_side(t, what: str, rank_ok) -> None:
    if not rank_ok(t):
        raise ValueError(f"{what} has the shape {tuple(t.shape)}")
    if t.shape[0] > _wire.MAX_IMAGE_SIDE or t.shape[1] > _wire.MAX_IMAGE_SIDE:
        raise ValueError(f"{what} is at most {_wire.MAX_IMAGE_SIDE} pixels on a side, got "
                         f"{tuple(t.shape)}")


def _no(**kw) -> None:
    """Arguments of the scene API that Caliper does not support: refused when given."""
    for name, (value, default, what) in kw.items():
        if value is not default and value != default:
            raise _not_built(f"{name}=", what)


def _check_ids(ids, n: int, what: str):
    t = _array(ids, "class_ids", "int")
    if t.ndim != 1 or t.shape[0] != n:
        raise ValueError(f"class_ids must be ({what},), got {tuple(t.shape)}")
    return t


def _check_color_image(x, what: str, gray: bool):
    """A colour image (H, W, 3 or 4), or (H, W) when ``gray``: u8, or floats
    in [0, 1]."""
    torch = _TORCH or _torch()
    t = _array(x, what, "any")
    if t.dtype != torch.uint8 and t.dtype not in _float_dtypes():
        raise ValueError(f"{what} must be uint8 or floats in [0, 1], got {t.dtype}")
    _check_side(t, what, lambda u: (u.ndim == 3 and u.shape[2] in (3, 4)) or
                (gray and u.ndim == 2))
    return t

"""Batch snapshots and copies to host memory."""
from __future__ import annotations

import math
import time

from . import _device, _wire
from ._convert import _keep, _upload, finite_range
from ._scene_checks import _torch
from ._scene_records import Batch, _Spec
from ._scene_state import SceneState


def _together(a, b):
    """Two arrays on one device for a calculation. An array in host memory goes to the device of the
    other array."""
    device = b.device if _device.of(a.device).host else a.device
    return tuple(t if t.device == device else _upload(t, device) for t in (a, b))


def _to_host(arrays: dict):
    """Queue a copy of each array into host memory, pinned for a device source. Returns the copies and
    one event for each device, which marks the end of its copies."""
    torch = _torch()
    host: dict = {}
    devices: dict = {}
    for name, t in arrays.items():
        queued = not _device.of(t.device).host
        out = torch.empty(t.shape, dtype=t.dtype, device=_device.HOST, pin_memory=queued)
        host[name] = out.copy_(t, non_blocking=queued)
        if queued:
            devices[t.device] = None
    return host, tuple(_device.mark(d) for d in devices)


def _stride(count: int, size: int, device):
    from ._dataview import _stride as stride
    return stride(count, size, device)


def _rgba(t, torch, image: bool = False):
    """Colours (N, 3 or 4) or a colour image (H, W, 3 or 4) as RGBA u8, on its
    device: floats in [0, 1] scaled, a missing alpha 255. A grey image (H, W)
    stays as it is."""
    f32, u8 = torch.float32, torch.uint8
    if t.dtype != u8:
        t = (t.to(f32).clamp(0.0, 1.0) * 255.0 + 0.5).to(u8)
    if t.shape[-1] == 3 and t.ndim == (3 if image else 2):
        pad = torch.full(tuple(t.shape[:-1]) + (1,), 255, dtype=u8, device=t.device)
        t = torch.cat([t, pad], -1)
    return t


def _snapshot(st: SceneState, path: str, spec: _Spec, static: bool) -> Batch:
    """Build the batch on the arrays' devices and queue its copies into host
    memory. Never waits for a device."""
    torch = _torch()
    f32, i32, u8 = torch.float32, torch.int32, torch.uint8
    params = dict(spec.params)
    arrays: dict = {}
    cast: dict = {}
    axes = None
    stats = None
    if spec.encoded is not None:                     # host bytes: no device work
        import numpy as np
        return Batch(st.name, path, spec.part, 0, time.monotonic_ns(), static, params,
                     {}, None, nbytes=len(spec.encoded),
                     arrays={"pixels": np.frombuffer(spec.encoded, np.uint8)})
    pos = spec.positions
    for t in (pos, spec.colors, spec.values, spec.half_sizes, spec.corners, *spec.extra.values()):
        _keep(t)
    sample = None                       # the default budget's stride: (count, size, per segment)
    if pos is not None:
        n = pos.shape[0]
        if spec.part == _wire.PART_POINTS and n > _wire.DEFAULT_MAX_POINTS:
            sample = (n, _wire.DEFAULT_MAX_POINTS, False)
            axes = [{"dim": "point", "start": 0, "step": 1, "count": n, "size": sample[1]}]
        elif spec.part == _wire.PART_LINES and params["mode"] == _wire.LINES_SEGMENTS and \
                n // 2 > _wire.SCENE_DEFAULT_MAX_ITEMS:
            sample = (n // 2, _wire.SCENE_DEFAULT_MAX_ITEMS, True)
            axes = [{"dim": "segment", "start": 0, "step": 1, "count": n // 2,
                     "size": sample[1]}]

    def rows(t):
        """The rows of ``t`` the budget keeps, gathered on t's own device."""
        if sample is None:
            return t
        idx = _stride(sample[0], sample[1], t.device)
        if sample[2]:                   # both vertices of each kept segment
            idx = (idx[:, None] * 2 + torch.arange(2, device=t.device)).reshape(-1)
        return t.index_select(0, idx)

    def flt(t):
        return t if t.dtype == f32 else t.to(f32)

    def intg(t):
        if isinstance(t, (list, tuple)):
            return torch.tensor(t, dtype=i32, device=_device.HOST)
        return t if t.dtype == i32 else t.to(i32)

    bounds_src = []
    if spec.part == _wire.PART_BOXES:
        if spec.corners is not None:                 # 2-D corners to centres and half sizes
            c4 = flt(spec.corners)
            lo = torch.minimum(c4[:, :2], c4[:, 2:])
            hi = torch.maximum(c4[:, :2], c4[:, 2:])
            centers, half = (lo + hi) * 0.5, (hi - lo) * 0.5
        else:
            centers, half = flt(spec.positions), flt(spec.half_sizes)
        arrays["centers"], arrays["half_sizes"] = centers, half
        centers, half = _together(centers, half)
        reach = half.abs()
        if "rotations" in spec.extra:               # a rotated box: its bounding sphere
            reach = torch.linalg.vector_norm(half, dim=1, keepdim=True).expand_as(half)
        bounds_src = [centers - reach, centers + reach]
    elif pos is not None:
        arrays[spec.first] = rows(flt(pos))
        bounds_src = [arrays[spec.first]]
    if spec.colors is not None:
        c = _rgba(spec.colors, torch)
        arrays["colors"] = c if spec.per_item else rows(c)
    vals = None
    if spec.values is not None:
        vals = flt(spec.values)
        vals = vals if spec.per_item else rows(vals)
        arrays["values"] = vals
    if spec.values is not None or spec.depth:
        params["colormap"] = spec.cmap
        params["flags"] = (_wire.SNAP_AUTO_VMIN if spec.vmin is None else 0) | \
                          (_wire.SNAP_AUTO_VMAX if spec.vmax is None else 0)
        params["vmin"] = 0.0 if spec.vmin is None else float(spec.vmin)
        params["vmax"] = 1.0 if spec.vmax is None else float(spec.vmax)
    for name, t in spec.extra.items():
        if name in ("radii", "rotations"):
            arrays[name] = rows(flt(t)) if name == "radii" else flt(t)
        elif name == "vectors":
            arrays[name] = flt(t)
            origins, vectors = _together(arrays["origins"], arrays[name])
            bounds_src = [origins, origins + vectors]
        elif name in ("normals", "uvs"):
            arrays[name] = flt(t)
        elif name == "class_ids":
            arrays[name] = rows(intg(t))
        elif name in ("strip_lengths", "indices"):
            arrays[name] = intg(t)
        elif name == "texture":
            arrays[name] = _rgba(t, torch, image=True)
        elif name == "pixels":
            if spec.depth:
                arrays[name] = t if t.dtype == torch.uint16 else flt(t)
            elif spec.segmentation:
                if t.dtype == u8:
                    arrays[name] = t
                else:                                # u16 on the wire, cast on the host once copied
                    arrays[name] = t.to(torch.int64).clamp(0, _wire.MAX_CLASS_ID).to(i32)
                    cast[name] = "<u2"
            else:
                arrays[name] = _rgba(t, torch, image=True)
    # The stats: value range and per-axis bounds, on the arrays' devices.
    bounds = vrange = None
    if bounds_src and bounds_src[0].shape[0]:
        allp = torch.cat(bounds_src, 0) if len(bounds_src) > 1 else bounds_src[0]
        bounds = torch.empty((allp.shape[1], 2), dtype=f32, device=allp.device)
        finite_range(allp, bounds[:, 0], bounds[:, 1], dim=0)
        bounds = bounds.reshape(-1)
    ranged = vals if vals is not None and vals.shape[0] else None
    if spec.depth:                                   # the depths in scene units, without the zeros
        ranged = arrays["pixels"].to(f32) * params["scale"]
        ranged.masked_fill_(ranged == 0, math.nan)
    if ranged is not None:
        vrange = torch.empty(2, dtype=f32, device=ranged.device)
        finite_range(ranged, vrange[0], vrange[1])
    if spec.depth:
        stats = [None, None, 0]
    elif spec.part in (_wire.PART_IMAGE,):
        stats = None
    else:
        stats = [None, None, st.dims_at(path)]
    nbytes = sum(t.numel() * t.element_size() for t in arrays.values())
    host, events = _to_host({k: t for k, t in (*arrays.items(), ("_bounds", bounds), ("_vrange", vrange))
                             if t is not None})
    if stats is not None:
        stats[0], stats[1] = host.get("_vrange"), host.get("_bounds")
    return Batch(st.name, path, spec.part, 0, time.monotonic_ns(), static, params,
                 {k: v for k, v in host.items() if not k.startswith("_")}, stats, axes, events,
                 nbytes, cast)

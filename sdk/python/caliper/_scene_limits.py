"""Wire and resource sizes for one scene batch."""
from __future__ import annotations

from . import _wire
from ._scene_checks import _torch
from ._scene_records import _Spec


def _frame_bytes(spec: _Spec) -> int:
    """The bytes of the batch's arrays on the wire, from their shapes, after
    the default data view's budget."""
    if spec.encoded is not None:
        return len(spec.encoded)
    out = 0
    if spec.positions is not None:
        n, d = spec.positions.shape
        rows = n
        if spec.part == _wire.PART_POINTS:
            rows = min(n, _wire.DEFAULT_MAX_POINTS)
        elif spec.part == _wire.PART_LINES and spec.params["mode"] == _wire.LINES_SEGMENTS:
            rows = 2 * min(n // 2, _wire.SCENE_DEFAULT_MAX_ITEMS)
        out += rows * d * 4
    else:
        rows = (spec.corners.shape[0] if spec.corners is not None else 0)
        out += rows * 16
    for t in (spec.colors, spec.values):
        if t is not None:
            out += (t.shape[0] if spec.per_item else rows) * 4       # RGBA u8 or f32
    if spec.half_sizes is not None:
        out += spec.half_sizes.numel() * 4
    for name, t in spec.extra.items():
        if isinstance(t, (list, tuple)):
            out += len(t) * 4
        elif name in ("radii", "class_ids"):
            out += rows * 4
        elif name in ("pixels", "texture"):
            torch = _torch()
            h, w = t.shape[0], t.shape[1]
            if t.ndim == 3:
                bps = 4
            elif spec.depth:
                bps = 2 if t.dtype == torch.uint16 else 4
            elif spec.segmentation:
                bps = 1 if t.dtype == torch.uint8 else 2
            else:
                bps = 1
            out += h * w * bps
        else:
            out += t.numel() * 4
    return out


def _check_resource_limits(spec: _Spec) -> None:
    """Refuse a batch whose piece form would need a single RESOURCE above its protocol limit."""
    if spec.encoded is not None:
        return
    buf_max = _wire.RESOURCE_VERSION_MAX_BYTES
    tex_max = _wire.RESOURCE_TEXTURE_VERSION_MAX_BYTES
    buf = tex = 0
    if spec.part == _wire.PART_POINTS:
        rows = min(spec.positions.shape[0], _wire.DEFAULT_MAX_POINTS)
        buf = rows * 32
    elif spec.part == _wire.PART_LINES:
        v, d = spec.positions.shape
        mode = spec.params["mode"]
        if mode == _wire.LINES_SEGMENTS:
            segs = min(v // 2, _wire.SCENE_DEFAULT_MAX_ITEMS)
            buf = max(segs * 32, 2 * segs * d * 4)
        elif mode == _wire.LINES_STRIPS:
            buf = max(max(0, v - 1) * 32, v * d * 4)
        else:
            e = spec.extra["indices"].shape[0]
            buf = max(e * 32, v * d * 4)
    elif spec.part == _wire.PART_ARROWS:
        buf = spec.positions.shape[0] * 32
    elif spec.part == _wire.PART_BOXES:
        rows = spec.corners.shape[0] if spec.corners is not None else spec.positions.shape[0]
        buf = rows * 64
    elif spec.part == _wire.PART_MESH:
        v = spec.positions.shape[0]
        faces = spec.extra["indices"].shape[0] * 12 if "indices" in spec.extra else v * 4
        buf = max(v * 32, faces)
        if "texture" in spec.extra:
            t = spec.extra["texture"]
            tex = t.shape[0] * t.shape[1] * 4
    elif spec.part == _wire.PART_IMAGE:
        px = spec.extra["pixels"]
        tex = px.shape[0] * px.shape[1] * 4
    if buf > buf_max:
        raise ValueError(f"this batch needs a {buf}-byte buffer resource, more than the "
                         f"{buf_max >> 20} MiB resource version limit")
    if tex > tex_max:
        raise ValueError(f"this batch needs a {tex}-byte texture resource, more than the "
                         f"{tex_max >> 20} MiB texture resource version limit")

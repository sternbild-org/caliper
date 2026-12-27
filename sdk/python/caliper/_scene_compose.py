"""Entity transforms in column-major order."""
from __future__ import annotations

from . import _device
from ._convert import _keep, _upload
from ._scene_checks import _float_dtypes, _real, _torch
from ._scene_snapshot import _to_host


def _compose(d: int, translation, rotation, scale, matrix):
    """The column-major 4 x 4 matrix of an entity transform as (16,) f32, on
    the host for numbers and arrays, on the device for a tensor (a pinned
    copy). Returns the matrix and the events that mark the end of its copy."""
    torch = _torch()
    given = [x for x in (translation, rotation, scale, matrix) if isinstance(x, torch.Tensor)]
    host = torch.device(_device.HOST)
    target = next((x.device for x in given if _device.queues_copies(x.device)), host)
    for x in given:
        _keep(x)

    def place(t):
        if t.device == target:
            return t
        return t.to(host) if target == host else _upload(t, target)

    def vec(x, what, sizes):
        if isinstance(x, torch.Tensor):
            t = (x.detach() if x.requires_grad else x)
            if t.dtype not in _float_dtypes() and (t.dtype.is_complex or t.dtype == torch.bool):
                raise ValueError(f"{what} must hold numbers, got {t.dtype}")
            t = t.to(torch.float32)
        else:
            if _real(x):
                x = [x]
            try:
                t = torch.as_tensor(x, dtype=torch.float32, device=host)
            except (TypeError, ValueError, RuntimeError) as e:
                raise TypeError(f"{what} must be numbers, an array or a tensor: {e}") from None
        if t.ndim > 1:
            t = t.reshape(-1) if t.numel() in sizes and t.ndim == 2 and 1 in t.shape else t
        if t.ndim != 1 or t.shape[0] not in sizes:
            raise ValueError(f"{what} must be {' or '.join(map(str, sizes))} numbers, got shape "
                             f"{tuple(t.shape)}")
        return place(t)

    if matrix is not None:
        if isinstance(matrix, torch.Tensor):
            m = matrix.detach() if matrix.requires_grad else matrix
            m = place(m.to(torch.float32))
        else:
            try:
                m = torch.as_tensor(matrix, dtype=torch.float32, device=host)
            except (TypeError, ValueError, RuntimeError) as e:
                raise TypeError(f"matrix must be a (4, 4) array or tensor: {e}") from None
        if tuple(m.shape) != (4, 4):
            raise ValueError(f"matrix must be (4, 4), got {tuple(m.shape)}")
        out = m.t().reshape(16)
    else:
        out = torch.eye(4, dtype=torch.float32, device=target)
        if d == 3:
            t = vec(translation, "translation", (3,)) if translation is not None else None
            q = vec(rotation, "rotation", (4,)) if rotation is not None else None
            s = vec(scale, "scale", (1, 3)) if scale is not None else None
        else:
            t = vec(translation, "translation", (2,)) if translation is not None else None
            q = vec(rotation, "rotation", (1,)) if rotation is not None else None
            s = vec(scale, "scale", (1, 2)) if scale is not None else None
        r = torch.eye(3, dtype=torch.float32, device=target)
        if q is not None and d == 3:
            q = q / torch.linalg.vector_norm(q).clamp_min(1e-30)
            x, y, z, w = q[0], q[1], q[2], q[3]
            r = torch.stack([
                torch.stack([1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)]),
                torch.stack([2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)]),
                torch.stack([2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)])])
        elif q is not None:
            c, sn = torch.cos(q[0]), torch.sin(q[0])
            zero, one = torch.zeros_like(c), torch.ones_like(c)
            r = torch.stack([torch.stack([c, -sn, zero]), torch.stack([sn, c, zero]),
                             torch.stack([zero, zero, one])])
        if s is not None:
            sv = s.expand(d) if s.shape[0] == 1 else s
            if d == 2:
                sv = torch.cat([sv, torch.ones(1, dtype=torch.float32, device=target)])
            r = r * sv.reshape(1, 3)
        out[:3, :3] = r
        if t is not None:
            out[:d, 3] = t
        out = out.t().reshape(16)
    copies, events = _to_host({"matrix": out})
    return copies["matrix"], events

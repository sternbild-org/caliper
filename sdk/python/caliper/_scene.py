"""caliper.scene: scenes on the network route.

The scene calls of Caliper LIB on the scenes of the protocol 3.2 draft
(docs/reference/wire-protocol-3-2.md): ``caliper.scene(name, space=, up=,
units=, rate=, view_camera=)`` and, on the scene it returns, ``points``,
``lines`` (segments, strips and index-pair edges), ``arrows``, ``boxes``,
``mesh``, ``image``, ``depth``, ``segmentation``, ``camera``, ``transform``,
``classes`` and ``clear``. Only ``caliper.serve()`` and a hub that it connects
to carry scenes so far; with only the shared-memory session or the
in-process window open, a scene call warns once and does nothing there.

A call, on the thread that makes it:

* checks every argument from host metadata only (shapes, dtypes, devices, the
  scene's limits and what the entity can hold), so a bad call raises at once,
  attached or not;
* for a primitive with no viewer of the scene attached, returns False after
  those checks, unless the batch is static: a static batch is the scene's
  setup, so it is snapshotted once at the call even with nothing attached, and
  the producer retains it for every viewer that subscribes later;
* otherwise, within the batch's rate limit, builds the snapshot once: the
  casts (floats to f32, integers to i32, colours and colour images to RGBA
  u8), the per-axis bounds and value range, the composition of an entity
  transform given as tensors, all on the arrays' own device; the default
  data view's budget samples points and segments by stride; and each array is
  copied with ``non_blocking=True`` into pinned host memory, after which one
  framework event for each device is recorded. The network thread
  (caliper/_net_scene.py) reads the copies once the events have completed.

Nothing here waits for a device that Caliper has an adapter for, Metal or CUDA:
there is no ``.item()``, ``.cpu()`` of a device tensor, ``.numpy()``,
``.tolist()`` or ``synchronize()``. A tensor of another device goes to host
memory at the call, and that copy waits.

Cameras, entity transforms, the class table and clears are small: the
producer keeps them whether or not anything is attached, and a later viewer
receives them in the scene's state. They are never dropped by a rate limit.
A clear applies at once to what the producer keeps.

``data_view=``, ``items=``, ``blend=`` and the instance arrays of a mesh are not
supported and raise NotImplementedError.

Thread safety: ``_scene_state._lock`` guards the ``SCENES`` mapping. Each ``SceneState``
holds its own ``lock``, which guards its sequence counter, retained state,
and admission sets. A scene call runs all tensor work outside ``st.lock``.
It then holds ``st.lock`` to assign its sequence number, update retained
state, read subscribed routes, and queue the item. ``SceneRoute.join`` holds
``st.lock`` to copy retained state references and enter the viewer in one
step. It finishes host arrays outside ``st.lock``. Lock order is ``_lock``,
then ``st.lock``, then ``SceneRoute.lock``. ``NetRing.lock`` never nests
around ``st.lock``.
"""
from __future__ import annotations

import math
import time

from . import _device, _programs, _wire
from ._colors_gen import CATEGORICAL_PALETTE
from ._scene_checks import _CMAPS as _CMAPS
from ._scene_checks import (
    _array,
    _check_color_image,
    _check_colors,
    _check_holds,
    _check_ids,
    _check_labels,
    _check_name,
    _check_opacity,
    _check_path,
    _check_range_args,
    _check_rows,
    _check_side,
    _check_static,
    _check_static_rate,
    _check_view_camera,
    _check_width,
    _flat,
    _float_dtypes,
    _no,
    _not_built,
    _one_colour,
    _real,
    _rows,
    _torch,
)
from ._scene_compose import _compose
from ._scene_limits import _check_resource_limits, _frame_bytes
from ._scene_records import Batch, Classes, Clear, Transform, _Spec
from ._scene_routes import _ensure_routes, _scene_routes, _watching
from ._scene_routes import attach_ring as attach_ring
from ._scene_snapshot import _snapshot
from ._scene_state import DEFAULT_RATE_HZ as DEFAULT_RATE_HZ
from ._scene_state import (
    SCENES,
    SceneState,
    _interval,
    _live,
    _state_for,
    forget,
)

__all__ = ["scene", "Scene", "SceneState", "Batch", "Transform", "Classes", "Clear", "SCENES",
           "forget"]

KIND_SCENE = int(_wire.Kind.SCENE)
PART_ORDER = {p: i for i, p in enumerate(_wire.PARTS)}
IMAGE_FORMS = {b"\x89PNG\r\n\x1a\n": _wire.FORMAT_PNG, b"\xff\xd8\xff": _wire.FORMAT_JPEG}
# The 16 colours that categorical points draw with (caliper_scene::kPalette):
# a class id without a colour of its own takes colour id mod 16.
PALETTE = CATEGORICAL_PALETTE


def scene(name: str = "scene", *, space: str = "3d", up=None, units: str = "m", rate=None,
          data_view=None, view_camera=None) -> "Scene":
    """See caliper.scene."""
    _check_name(name)
    if data_view is not None:
        raise _not_built("caliper.scene(data_view=...)", "scene data views")
    if space not in (_wire.SPACE_3D, _wire.SPACE_2D):
        raise ValueError(f"space must be '3d' or '2d', got {space!r}")
    axes = _wire.UP_AXES_3D if space == _wire.SPACE_3D else _wire.UP_AXES_2D
    if up is None:
        up = "+y" if space == _wire.SPACE_3D else "-y"
    if up not in axes:
        raise ValueError(f"up must be one of {list(axes)} in a {space} scene, got {up!r}")
    if not isinstance(units, str) or len(units.encode("utf-8")) > _wire.UNITS_MAX:
        raise ValueError(f"units must be a str of at most {_wire.UNITS_MAX} bytes, got {units!r}")
    if rate is not None:
        _interval(rate)
    vc = None if view_camera is None else _check_view_camera(view_camera, space)
    import caliper
    routes = caliper._routes or caliper._auto_routes()
    st = _state_for(name, space, up, units, rate, vc)
    for sr in _scene_routes(routes):
        sr.ensure(st)
    return Scene(st)


class Scene:
    """A scene of entities, drawn in one 3-D or 2-D space, returned by [`scene`][caliper.scene].

    Each entity holds batches of primitives, a camera or an entity transform. A primitive call
    (`points`, `lines`, `arrows`, `boxes`, `mesh`, `image`, `depth`, `segmentation`) logs one part
    of one entity and returns `True` if a route took a snapshot. It returns `False` when every
    route skipped it: nothing is attached, or the rate limit dropped it. `camera`, `transform`,
    `classes` and `clear` are kept whether or not anything is attached, and return `True`.

    Every call checks its arguments from host metadata only, so a bad call raises at once, attached
    or not ([Scene Calls](scene-calls.md#primitives)). A call on a scene that
    [`remove`][caliper.remove] dropped makes it again, empty. Only [`serve`][caliper.serve] and a
    hub that it connects to carry scenes; with only the shared-memory session or the in-process
    window open, a scene call warns once and does nothing there. `data_view=`, `items=`, `blend=`
    and the instance arrays of a mesh are not supported and raise `NotImplementedError`.

    Attributes:
        name (str): The scene id.
        space (str): `"3d"` or `"2d"`.
        up (str): The axis a 3-D view keeps upright, or the direction of y in 2-D.
        units (str): The unit note shown with the view.
        rate (float | None): The default rate limit of each batch, `None` for 60 per second.
        view_camera (dict | str | None): The camera a 3-D view opens on, `None` for the fit.
    """
    __slots__ = ("_s",)

    def __init__(self, state: SceneState):
        self._s = state

    name = property(lambda self: self._s.name)
    space = property(lambda self: self._s.space)
    up = property(lambda self: self._s.up)
    units = property(lambda self: self._s.units)
    rate = property(lambda self: self._s.rate)
    view_camera = property(lambda self: self._s.view_camera)

    def __repr__(self) -> str:
        s = self._s
        return f"<caliper.Scene {s.name!r} {s.space} up={s.up} units={s.units!r}>"

    def _watched(self) -> bool:
        """Whether a viewer of a network route watches the scene now (lists the scene first)."""
        _live(self._s)
        return bool(_watching(self._s))

    # -- primitives ------------------------------------------------------------
    def points(self, path, positions, *, colors=None, values=None, cmap="viridis", vmin=None,
               vmax=None, class_ids=None, radii=None, labels=None, items=None, blend="normal",
               static=False, rate=None) -> bool:
        """Log a batch of points at entity `path`, replacing the points it held.

        Points are drawn as discs of a few pixels unless `radii` is given. Give at most one of
        `colors` and `values`. A static batch is the setup of the scene ([Static Items](scene-calls.md#static-items)).

        Args:
            path (str): The entity path: 0 to 16 segments of `[A-Za-z0-9_.-]{1,63}` joined by `/`, at
                most 255 bytes. The empty string is the root.
            positions (Tensor | ndarray | Sequence): Positions `(N, D)`, with D 3 in a 3-D scene and 2 in
                a 2-D scene or under a camera. At most 4,194,304 points.
            colors (Tensor | tuple | None): Colors `(N, 3)` or `(N, 4)` as uint8 or floats in [0, 1], or
                one color for all as a tuple of 3 or 4 integers from 0 to 255 or floats from 0 to 1. A
                missing alpha is 255.
            values (Tensor | None): Values `(N,)` drawn through `cmap`.
            cmap (str | int): `"viridis"`, `"magma"` or `"rdbu"`, or 0, 1 or 2.
            vmin (float | None): Fixed lower end of the value range. `None` computes that end on the
                device. Each end is independent.
            vmax (float | None): Fixed upper end of the value range, as for `vmin`.
            class_ids (Tensor | None): Integer class ids `(N,)`, colored by the class table of
                [`classes`][caliper.Scene.classes].
            radii (Tensor | float | None): Radii `(N,)` or one number above 0, in scene units.
            labels (str | Sequence[str] | None): One label for all points, or one per point. Each is at
                most 63 bytes, and at most 4,096 labels.
            items (None): Not supported (picking and linked selection).
            blend (str): Only `"normal"`. Caliper does not support additive blending.
            static (bool): Copy the batch once at the call and retain it for every viewer.
            rate (float | None): Snapshots per second for this batch. `None` takes the rate of the
                scene ([Rate Limits](scene-calls.md#rate-limits)).

        Returns:
            bool: `True` if a route took a snapshot, `False` if every route skipped it.

        Raises:
            TypeError: When `path` is not a string, `static` is not a bool, or an argument has the
                wrong type.
            ValueError: When `path` is not an entity path, `colors` and `values` are given together, a
                shape, dtype or row count does not fit, a batch is over the limits, the entity cannot
                hold points, or the scene is at its limit of 1,024 entities or 2,048 batches.
            NotImplementedError: When `items` or `blend` is not its default.
        """
        _no(items=(items, None, "picking and linked selection"),
            blend=(blend, "normal", "additive blending"))
        st = self._s
        _check_path(path)
        iv = _check_static_rate(static, rate)
        _check_holds(st, path, _wire.PART_POINTS)
        pos = _check_rows(st, path, positions, "positions", _wire.MAX_BATCH_POINTS)
        n = pos.shape[0]
        color, ct, vt = _check_colors(colors, values, lambda r: r == n, "N")
        cm = _check_range_args(cmap, vmin, vmax)
        params, extra = {}, {}
        if radii is not None:
            if _real(radii):
                if not (math.isfinite(radii) and radii > 0):
                    raise ValueError(f"radii must be above 0, got {radii!r}")
                params["radius"] = float(radii)
            else:
                rt = _array(radii, "radii", "float")
                if rt.ndim != 1 or rt.shape[0] != n:
                    raise ValueError(f"radii must be (N,) or one number, got {tuple(rt.shape)}")
                extra["radii"] = rt
        if class_ids is not None:
            extra["class_ids"] = _check_ids(class_ids, n, "N")
        if labels is not None:
            params["labels"] = _check_labels(labels, n)
        if color is not None:
            params["color"] = color
        spec = _Spec(_wire.PART_POINTS, pos, ct, vt, cm, vmin, vmax, params, extra=extra)
        return _log(st, path, spec, static, iv)

    def lines(self, path, positions, *, indices=None, strip_lengths=None, colors=None,
              values=None, cmap="viridis", vmin=None, vmax=None, color_per=None, width=2.0,
              blend="normal", static=False, rate=None) -> bool:
        """Log a batch of lines at entity `path`, replacing the lines it held.

        `positions` holds the vertices. Without `indices` and `strip_lengths`, vertices 2k and 2k + 1
        form segment k. With `strip_lengths`, consecutive vertices form strips. With `indices`, each
        row is an edge between two vertices, as PyTorch Geometric's `edge_index.T`.

        Colors belong to the vertices, the strips or the edges. `color_per` says which; `None` reads it
        from the row count of `colors` or `values`, and a count that fits two raises `ValueError`.

        Args:
            path (str): The entity path, as for [`points`][caliper.Scene.points].
            positions (Tensor | ndarray | Sequence): Vertices `(V, D)`, with D 3 in a 3-D scene and 2 in
                a 2-D scene or under a camera. At most 4,194,304 vertices. Segments need an even V.
            indices (Tensor | None): Integer index pairs `(E, 2)`, at most 4,194,304 edges. A `(2, E)`
                array raises `ValueError` and names the fix. Not together with `strip_lengths`.
            strip_lengths (Sequence[int] | Tensor | None): The vertices of each strip, `(S,)`, at least
                1 each and adding up to V, at most 1,048,576 strips. Lengths in a device tensor are
                checked once their copy reaches host memory; a batch that fails there is dropped with a
                warning, after the call returned `True`.
            colors (Tensor | tuple | None): Colors `(rows, 3)` or `(rows, 4)` as uint8 or floats in
                [0, 1], or one color for all, as for [`points`][caliper.Scene.points]. The rows are V,
                S or E.
            values (Tensor | None): Values `(rows,)` drawn through `cmap`. Not together with `colors`.
            cmap (str | int): `"viridis"`, `"magma"` or `"rdbu"`, or 0, 1 or 2.
            vmin (float | None): Fixed lower end of the value range. `None` computes that end on the
                device.
            vmax (float | None): Fixed upper end of the value range, as for `vmin`.
            color_per (str | None): `"vertex"`, `"strip"` or `"edge"`. `"strip"` needs `strip_lengths`
                and `"edge"` needs `indices`.
            width (float): Line width in pixels, above 0.
            blend (str): Only `"normal"`. Caliper does not support additive blending.
            static (bool): Copy the batch once at the call and retain it for every viewer.
            rate (float | None): Snapshots per second for this batch. `None` takes the rate of the
                scene.

        Returns:
            bool: `True` if a route took a snapshot, `False` if every route skipped it.

        Raises:
            TypeError: When `path` is not a string, `static` is not a bool, or an argument has the
                wrong type.
            ValueError: When `path` is not an entity path, `color_per` is unknown or does not fit the
                batch, `indices` and `strip_lengths` are given together, the vertex count is odd for
                segments, the strip lengths do not add up to V (when they are host data) or one is
                below 1, `colors` and `values` are given together, a shape, dtype or row count does not
                fit, a batch is over the limits, the entity cannot hold lines, or the scene is at its
                limit of 1,024 entities or 2,048 batches.
            NotImplementedError: When `blend` is not `"normal"`.
        """
        _no(blend=(blend, "normal", "additive blending"))
        if color_per not in (None, _wire.COLOR_PER_VERTEX, _wire.COLOR_PER_STRIP,
                             _wire.COLOR_PER_EDGE):
            raise ValueError(f"color_per must be 'vertex', 'strip', 'edge' or None, got "
                             f"{color_per!r}")
        if indices is not None and strip_lengths is not None:
            raise ValueError("indices and strip_lengths together: a batch holds segments, strips "
                             "or edges")
        st = self._s
        _check_path(path)
        iv = _check_static_rate(static, rate)
        _check_holds(st, path, _wire.PART_LINES)
        pos = _check_rows(st, path, positions, "positions", _wire.MAX_BATCH_POINTS)
        v = pos.shape[0]
        params = {"width": _check_width(width)}
        extra = {}
        colored = values is not None or (colors is not None and not _flat(colors))
        if indices is not None:
            it = _array(indices, "indices", "int")
            if it.ndim != 2 or it.shape[1] != 2:
                fix = (f"; pass edge_index.T, an (E, 2) array" if it.ndim == 2 and it.shape[0] == 2
                       else "")
                raise ValueError(f"indices has shape {tuple(it.shape)}{fix}" if fix else
                                 f"indices must be (E, 2), got {tuple(it.shape)}")
            e = it.shape[0]
            if e > _wire.MAX_BATCH_POINTS:
                raise ValueError(f"{e} edges, more than {_wire.MAX_BATCH_POINTS} in a batch")
            if color_per == _wire.COLOR_PER_STRIP:
                raise ValueError("color_per='strip' needs strip_lengths")
            if color_per is None and colored:
                r = _rows(colors if colors is not None else values)
                if r == v and r == e:
                    raise ValueError(f"{r} colour rows fit both the vertices and the edges; "
                                     "pass color_per='vertex' or 'edge'")
                color_per = _wire.COLOR_PER_EDGE if r == e else _wire.COLOR_PER_VERTEX
            params["mode"] = _wire.LINES_EDGES
            extra["indices"] = it
            if color_per == _wire.COLOR_PER_EDGE:
                params["color_per"] = _wire.COLOR_PER_EDGE
                rows_ok, rows = (lambda r: r == e), "E"
            else:
                rows_ok, rows = (lambda r: r == v), "V"
        elif strip_lengths is None:
            if v % 2:
                raise ValueError(f"segments need an even number of vertices, got {v}")
            if color_per in (_wire.COLOR_PER_STRIP, _wire.COLOR_PER_EDGE):
                raise ValueError(f"color_per={color_per!r} needs "
                                 f"{'strip_lengths' if color_per == 'strip' else 'indices'}")
            params["mode"] = _wire.LINES_SEGMENTS
            rows_ok, rows = (lambda r: r == v), "V"
        else:
            if color_per == _wire.COLOR_PER_EDGE:
                raise ValueError("color_per='edge' needs indices")
            if isinstance(strip_lengths, (list, tuple)) and all(
                    x.__class__ is int for x in strip_lengths):
                sl = strip_lengths                   # host ints: checked here
                s_count = len(sl)
                total, low = sum(sl), min(sl, default=1)
            else:
                sl = _array(strip_lengths, "strip_lengths", "int")
                if sl.ndim != 1:
                    raise ValueError(f"strip_lengths must be (S,), got {tuple(sl.shape)}")
                s_count = sl.shape[0]
                total = low = None
                # host data: the sum is checked here; a device tensor's once its copy is done
                # (_net_scene.finish drops the batch then)
                if _device.of(sl.device).host and s_count:
                    total, low = int(sl.sum()), int(sl.min())
            if s_count > _wire.MAX_BATCH_ITEMS:
                raise ValueError(f"{s_count} strips, more than {_wire.MAX_BATCH_ITEMS} in a batch")
            if total is not None:
                if s_count and low < 1:
                    raise ValueError("every strip length is at least 1")
                if total != v:
                    raise ValueError(f"the strip lengths add up to {total}, not to the {v} "
                                     "vertices of positions")
            params["mode"] = _wire.LINES_STRIPS
            extra["strip_lengths"] = sl
            if color_per is None and colored:
                r = _rows(colors if colors is not None else values)
                if r == v and r == s_count:
                    raise ValueError(f"{r} colour rows fit both the vertices and the strips; "
                                     "pass color_per='vertex' or 'strip'")
                color_per = _wire.COLOR_PER_STRIP if r == s_count else _wire.COLOR_PER_VERTEX
            if color_per == _wire.COLOR_PER_STRIP:
                params["color_per"] = _wire.COLOR_PER_STRIP
                rows_ok, rows = (lambda r: r == s_count), "S"
            else:
                rows_ok, rows = (lambda r: r == v), "V"
        color, ct, vt = _check_colors(colors, values, rows_ok, rows)
        cm = _check_range_args(cmap, vmin, vmax)
        if color is not None:
            params["color"] = color
        spec = _Spec(_wire.PART_LINES, pos, ct, vt, cm, vmin, vmax, params, extra=extra,
                     per_item=params.get("color_per") in (_wire.COLOR_PER_STRIP,
                                                           _wire.COLOR_PER_EDGE))
        return _log(st, path, spec, static, iv)

    def arrows(self, path, origins, vectors, *, colors=None, values=None, cmap="viridis",
               vmin=None, vmax=None, width=2.0, static=False, rate=None) -> bool:
        """Log a batch of arrows at entity `path`, replacing the arrows it held.

        Each arrow starts at an origin and runs along its vector. The head is a fifth of the length.
        Colors work as for [`points`][caliper.Scene.points].

        Args:
            path (str): The entity path, as for [`points`][caliper.Scene.points].
            origins (Tensor | ndarray | Sequence): Origins `(N, D)`, with D 3 in a 3-D scene and 2 in a
                2-D scene or under a camera. At most 1,048,576 arrows.
            vectors (Tensor | ndarray | Sequence): Vectors `(N, D)`, with the shape of `origins`.
            colors (Tensor | tuple | None): Colors `(N, 3)` or `(N, 4)`, or one color for all.
            values (Tensor | None): Values `(N,)` drawn through `cmap`. Not together with `colors`.
            cmap (str | int): `"viridis"`, `"magma"` or `"rdbu"`, or 0, 1 or 2.
            vmin (float | None): Fixed lower end of the value range. `None` computes that end on the
                device.
            vmax (float | None): Fixed upper end of the value range, as for `vmin`.
            width (float): Arrow width in pixels, above 0.
            static (bool): Copy the batch once at the call and retain it for every viewer.
            rate (float | None): Snapshots per second for this batch. `None` takes the rate of the
                scene.

        Returns:
            bool: `True` if a route took a snapshot, `False` if every route skipped it.

        Raises:
            TypeError: When `path` is not a string, `static` is not a bool, or an argument has the
                wrong type.
            ValueError: When `path` is not an entity path, `vectors` does not have the shape of
                `origins`, `colors` and `values` are given together, a shape, dtype or row count does
                not fit, a batch is over the limits, the entity cannot hold arrows, or the scene is at
                its limit of 1,024 entities or 2,048 batches.
        """
        st = self._s
        _check_path(path)
        iv = _check_static_rate(static, rate)
        _check_holds(st, path, _wire.PART_ARROWS)
        o = _check_rows(st, path, origins, "origins", _wire.MAX_BATCH_ITEMS)
        vec = _check_rows(st, path, vectors, "vectors", _wire.MAX_BATCH_ITEMS)
        n = o.shape[0]
        if vec.shape[0] != n:
            raise ValueError(f"vectors must be ({n}, {o.shape[1]}), like origins, got "
                             f"{tuple(vec.shape)}")
        color, ct, vt = _check_colors(colors, values, lambda r: r == n, "N")
        cm = _check_range_args(cmap, vmin, vmax)
        params = {"width": _check_width(width)}
        if color is not None:
            params["color"] = color
        spec = _Spec(_wire.PART_ARROWS, o, ct, vt, cm, vmin, vmax, params,
                     extra={"vectors": vec}, first="origins")
        return _log(st, path, spec, static, iv)

    def boxes(self, path, centers=None, half_sizes=None, *, corners=None, rotations=None,
              colors=None, class_ids=None, labels=None, fill=False, width=2.0, items=None,
              static=False, rate=None) -> bool:
        """Log a batch of boxes at entity `path`, replacing the boxes it held.

        Give `centers` and `half_sizes`, or in 2-D `corners`. A 3-D box may be rotated. Edges are drawn
        with `width`, and `fill` adds translucent faces.

        Args:
            path (str): The entity path, as for [`points`][caliper.Scene.points].
            centers (Tensor | ndarray | Sequence | None): Centers `(N, D)`, with D 3 in a 3-D scene and
                2 in a 2-D scene or under a camera. At most 1,048,576 boxes.
            half_sizes (Tensor | ndarray | Sequence | None): Half sizes `(N, D)`, with the shape of
                `centers`.
            corners (Tensor | None): 2-D boxes `(N, 4)` as `(x0, y0, x1, y1)`, converted to centers and
                half sizes on the device. Replaces `centers` and `half_sizes`.
            rotations (Tensor | None): Quaternions `(N, 4)` as x y z w, for 3-D boxes only.
            colors (Tensor | tuple | None): Colors `(N, 3)` or `(N, 4)`, or one color for all.
            class_ids (Tensor | None): Integer class ids `(N,)`, colored by the class table of
                [`classes`][caliper.Scene.classes].
            labels (str | Sequence[str] | None): One label for all boxes, or one per box. Each is at
                most 63 bytes, and at most 4,096 labels.
            fill (bool): Also draw translucent faces.
            width (float): Edge width in pixels, above 0.
            items (None): Not supported (picking and linked selection).
            static (bool): Copy the batch once at the call and retain it for every viewer.
            rate (float | None): Snapshots per second for this batch. `None` takes the rate of the
                scene.

        Returns:
            bool: `True` if a route took a snapshot, `False` if every route skipped it.

        Raises:
            TypeError: When `path` is not a string, `static` is not a bool, `fill` is not a bool,
                neither `corners` nor both `centers` and `half_sizes` are given, or an argument has the
                wrong type.
            ValueError: When `path` is not an entity path, `corners` is given together with `centers`
                or `half_sizes` or in a 3-D space, `rotations` is given in 2-D or does not fit, a
                shape, dtype or row count does not fit, a batch is over the limits, the entity cannot
                hold boxes, or the scene is at its limit of 1,024 entities or 2,048 batches.
            NotImplementedError: When `items` is given.
        """
        _no(items=(items, None, "picking and linked selection"))
        st = self._s
        _check_path(path)
        iv = _check_static_rate(static, rate)
        _check_holds(st, path, _wire.PART_BOXES)
        d = st.dims_at(path)
        if corners is not None:
            if centers is not None or half_sizes is not None:
                raise ValueError("corners replace centers and half_sizes: give one or the other")
            if d != 2:
                raise ValueError("corners give 2-D boxes; a 3-D box takes centers and half_sizes")
            ct4 = _array(corners, "corners", "float")
            if ct4.ndim != 2 or ct4.shape[1] != 4:
                raise ValueError(f"corners must be (N, 4) as (x0, y0, x1, y1), got "
                                 f"{tuple(ct4.shape)}")
            if ct4.shape[0] > _wire.MAX_BATCH_ITEMS:
                raise ValueError(f"{ct4.shape[0]} boxes, more than {_wire.MAX_BATCH_ITEMS} in a "
                                 "batch")
            c, h = None, None
            n = ct4.shape[0]
        else:
            if centers is None or half_sizes is None:
                raise TypeError("boxes takes centers and half_sizes, or corners")
            c = _check_rows(st, path, centers, "centers", _wire.MAX_BATCH_ITEMS)
            h = _check_rows(st, path, half_sizes, "half_sizes", _wire.MAX_BATCH_ITEMS)
            n = c.shape[0]
            if h.shape[0] != n:
                raise ValueError(f"half_sizes must be ({n}, {d}), like centers, got "
                                 f"{tuple(h.shape)}")
            ct4 = None
        extra = {}
        if rotations is not None:
            if d != 3:
                raise ValueError("rotations are for 3-D boxes only")
            rt = _array(rotations, "rotations", "float")
            if rt.ndim != 2 or rt.shape != (n, 4):
                raise ValueError(f"rotations must be ({n}, 4) quaternions x y z w, got "
                                 f"{tuple(rt.shape)}")
            extra["rotations"] = rt
        color, cc, _ = _check_colors(colors, None, lambda r: r == n, "N")
        if class_ids is not None:
            extra["class_ids"] = _check_ids(class_ids, n, "N")
        params = {"width": _check_width(width)}
        if not isinstance(fill, bool):
            raise TypeError(f"fill must be True or False, got {fill!r}")
        if fill:
            params["fill"] = True
        if labels is not None:
            params["labels"] = _check_labels(labels, n)
        if color is not None:
            params["color"] = color
        spec = _Spec(_wire.PART_BOXES, c, cc, None, 0, None, None, params, extra=extra,
                     first="centers", half_sizes=h, corners=ct4)
        return _log(st, path, spec, static, iv)

    def mesh(self, path, positions, indices=None, *, normals=None, colors=None, values=None,
             cmap="viridis", vmin=None, vmax=None, uvs=None, texture=None, instance_poses=None,
             instance_colors=None, instance_values=None, static=False, rate=None) -> bool:
        """Log a triangle mesh at entity `path`, replacing the mesh it held.

        Without `indices`, each three vertices form a triangle. Faces are flat without `normals`. The
        color comes from one of `colors`, `values`, or `uvs` with a `texture`. An index out of range
        draws as the last vertex.

        Args:
            path (str): The entity path, as for [`points`][caliper.Scene.points].
            positions (Tensor | ndarray | Sequence): Vertices `(V, D)`, with D 3 in a 3-D scene and 2 in
                a 2-D scene or under a camera. At most 4,194,304 vertices. Without `indices`, V is a
                multiple of 3.
            indices (Tensor | None): Triangles `(T, 3)` in any integer dtype, at most 4,194,304.
            normals (Tensor | None): Per-vertex normals `(V, 3)` for smooth shading.
            colors (Tensor | tuple | None): Per-vertex colors `(V, 3)` or `(V, 4)`, or one color for
                all.
            values (Tensor | None): Per-vertex values `(V,)` drawn through `cmap`.
            cmap (str | int): `"viridis"`, `"magma"` or `"rdbu"`, or 0, 1 or 2.
            vmin (float | None): Fixed lower end of the value range. `None` computes that end on the
                device.
            vmax (float | None): Fixed upper end of the value range, as for `vmin`.
            uvs (Tensor | None): Texture coordinates `(V, 2)`. Given together with `texture`, and
                instead of `colors` and `values`.
            texture (Tensor | None): A texture `(H, W, 3)` or `(H, W, 4)`, uint8 or floats in [0, 1],
                at most 8,192 pixels on a side.
            instance_poses (None): Not supported (instanced meshes).
            instance_colors (None): Not supported (instanced meshes).
            instance_values (None): Not supported (instanced meshes).
            static (bool): Copy the batch once at the call and retain it for every viewer.
            rate (float | None): Snapshots per second for this batch. `None` takes the rate of the
                scene.

        Returns:
            bool: `True` if a route took a snapshot, `False` if every route skipped it.

        Raises:
            TypeError: When `path` is not a string, `static` is not a bool, or an argument has the
                wrong type.
            ValueError: When `path` is not an entity path, a mesh without `indices` has a vertex count
                that is not a multiple of 3, `uvs` and `texture` are not given together or are given
                with `colors` or `values`, `colors` and `values` are given together, a shape, dtype or
                row count does not fit, a batch is over the limits, the entity cannot hold a mesh, or
                the scene is at its limit of 1,024 entities or 2,048 batches.
            NotImplementedError: When an instance argument is given.
        """
        _no(instance_poses=(instance_poses, None, "instanced meshes"),
            instance_colors=(instance_colors, None, "instanced meshes"),
            instance_values=(instance_values, None, "instanced meshes"))
        st = self._s
        _check_path(path)
        iv = _check_static_rate(static, rate)
        _check_holds(st, path, _wire.PART_MESH)
        pos = _check_rows(st, path, positions, "positions", _wire.MAX_BATCH_POINTS)
        v = pos.shape[0]
        extra = {}
        if indices is None:
            if v % 3:
                raise ValueError(f"a mesh without indices needs a multiple of 3 vertices, got {v}")
        else:
            it = _array(indices, "indices", "int")
            if it.ndim != 2 or it.shape[1] != 3:
                raise ValueError(f"indices must be (T, 3), got {tuple(it.shape)}")
            if it.shape[0] > _wire.MAX_BATCH_POINTS:
                raise ValueError(f"{it.shape[0]} triangles, more than {_wire.MAX_BATCH_POINTS} "
                                 "in a batch")
            extra["indices"] = it
        if normals is not None:
            nt = _array(normals, "normals", "float")
            if nt.ndim != 2 or nt.shape != (v, 3):
                raise ValueError(f"normals must be ({v}, 3), got {tuple(nt.shape)}")
            extra["normals"] = nt
        if (uvs is None) != (texture is None):
            raise ValueError("uvs and texture go together")
        if uvs is not None:
            if colors is not None or values is not None:
                raise ValueError("a mesh takes one of colors, values and uvs with a texture")
            ut = _array(uvs, "uvs", "float")
            if ut.ndim != 2 or ut.shape != (v, 2):
                raise ValueError(f"uvs must be ({v}, 2), got {tuple(ut.shape)}")
            tt = _check_color_image(texture, "texture", gray=False)
            extra["uvs"] = ut
            extra["texture"] = tt
        color, ct, vt = _check_colors(colors, values, lambda r: r == v, "V")
        cm = _check_range_args(cmap, vmin, vmax)
        params = {"color": color} if color is not None else {}
        spec = _Spec(_wire.PART_MESH, pos, ct, vt, cm, vmin, vmax, params, extra=extra)
        return _log(st, path, spec, static, iv)

    # -- images ------------------------------------------------------------------
    def image(self, path, image, *, opacity=1.0, static=False, rate=None) -> bool:
        """Log a color image at entity `path`, replacing the image it held.

        In a 3-D scene an image sits under a camera, in its pixel space, so log the
        [`camera`][caliper.Scene.camera] at a parent of `path` first.

        Args:
            path (str): The entity path, as for [`points`][caliper.Scene.points].
            image (Tensor | ndarray | bytes): A tensor `(H, W, 3)`, `(H, W, 4)` or `(H, W)` as uint8 or
                floats in [0, 1] (floats are converted on the device), at most 8,192 pixels on a side.
                Or the bytes of one JPEG or PNG frame, recognised by its signature, of at most 16 MiB.
            opacity (float): From 0 to 1.
            static (bool): Copy the batch once at the call and retain it for every viewer.
            rate (float | None): Snapshots per second for this batch. `None` takes the rate of the
                scene.

        Returns:
            bool: `True` if a route took a snapshot, `False` if every route skipped it.

        Raises:
            TypeError: When `path` is not a string, `static` is not a bool, or an argument has the
                wrong type.
            ValueError: When `path` is not an entity path, `opacity` is outside 0 to 1, the bytes are
                not one JPEG or PNG frame or are over 16 MiB, the shape or dtype does not fit, the
                image is over 8,192 pixels on a side, the entity cannot hold an image (in a 3-D scene,
                one that is not under a camera), or the scene is at its limit of 1,024 entities or
                2,048 batches.
        """
        st = self._s
        _check_path(path)
        iv = _check_static_rate(static, rate)
        _check_holds(st, path, _wire.PART_IMAGE)
        params = {"opacity": _check_opacity(opacity)}
        if isinstance(image, (bytes, bytearray, memoryview)):
            data = bytes(image)
            form = next((f for sig, f in IMAGE_FORMS.items() if data.startswith(sig)), None)
            if form is None:
                raise ValueError("encoded image bytes must be one JPEG or PNG frame")
            if len(data) > _wire.MAX_ENCODED_BYTES:
                raise ValueError(f"an encoded frame of {len(data)} bytes, more than "
                                 f"{_wire.MAX_ENCODED_BYTES}")
            params.update(form=_wire.FORM_ENCODED, format=form)
            spec = _Spec(_wire.PART_IMAGE, None, None, None, 0, None, None, params,
                         encoded=data)
            return _log(st, path, spec, static, iv)
        t = _check_color_image(image, "image", gray=True)
        params["form"] = _wire.FORM_COLOR
        spec = _Spec(_wire.PART_IMAGE, None, None, None, 0, None, None, params,
                     extra={"pixels": t})
        return _log(st, path, spec, static, iv)

    def depth(self, path, depth, *, scale=None, cmap="viridis", vmin=None, vmax=None, cloud=None,
              static=False, rate=None) -> bool:
        """Log a depth image at entity `path`, replacing the image it held.

        A depth image is an image part, so it replaces a color image at the same path, and it sits
        under a camera in a 3-D scene as an image does.

        Args:
            path (str): The entity path, as for [`points`][caliper.Scene.points].
            depth (Tensor | ndarray): Depths `(H, W)` as floats (cast to float32 on the device) or
                uint16, at most 8,192 pixels on a side.
            scale (float | None): Scene units per stored unit, above 0. `None` is 1 for floats and
                0.001 for uint16, millimetres as metres.
            cmap (str | int): `"viridis"`, `"magma"` or `"rdbu"`, or 0, 1 or 2.
            vmin (float | None): Fixed lower end of the range, in scene units. `None` computes that end
                on the device.
            vmax (float | None): Fixed upper end of the range, as for `vmin`.
            cloud (bool | None): Also draw the back-projected point cloud. `None` draws it under a
                camera.
            static (bool): Copy the batch once at the call and retain it for every viewer.
            rate (float | None): Snapshots per second for this batch. `None` takes the rate of the
                scene.

        Returns:
            bool: `True` if a route took a snapshot, `False` if every route skipped it.

        Raises:
            TypeError: When `path` is not a string, `static` is not a bool, `cloud` is not a bool or
                `None`, or an argument has the wrong type.
            ValueError: When `path` is not an entity path, `depth` is not floats or uint16 or not
                `(H, W)`, is over 8,192 pixels on a side, `scale` is not above 0, the entity cannot
                hold an image, or the scene is at its limit of 1,024 entities or 2,048 batches.
        """
        st = self._s
        _check_path(path)
        iv = _check_static_rate(static, rate)
        _check_holds(st, path, _wire.PART_IMAGE)
        torch = _torch()
        t = _array(depth, "depth", "any")
        u16 = t.dtype == torch.uint16
        if not u16 and t.dtype not in _float_dtypes():
            raise ValueError(f"depth must hold floats or uint16, got {t.dtype}")
        _check_side(t, "depth", lambda x: x.ndim == 2)
        if scale is None:
            scale = 0.001 if u16 else 1.0
        if isinstance(scale, bool) or not isinstance(scale, (int, float)) or \
                not (math.isfinite(scale) and scale > 0):
            raise ValueError(f"scale must be a number above 0, got {scale!r}")
        if cloud is None:
            cloud = st.under_camera(path)
        if not isinstance(cloud, bool):
            raise TypeError(f"cloud must be True, False or None, got {cloud!r}")
        cm = _check_range_args(cmap, vmin, vmax)
        params = {"form": _wire.FORM_DEPTH, "scale": float(scale), "cloud": cloud}
        spec = _Spec(_wire.PART_IMAGE, None, None, None, cm, vmin, vmax, params,
                     extra={"pixels": t}, depth=True)
        return _log(st, path, spec, static, iv)

    def segmentation(self, path, class_ids, *, opacity=0.5, static=False, rate=None) -> bool:
        """Log a segmentation image at entity `path`, replacing the image it held.

        Each pixel is a class id, colored by the class table of [`classes`][caliper.Scene.classes]. Ids
        travel as uint8 when the image is uint8 and as uint16 otherwise; an id outside 0 to 65,535 is
        clamped. The image sits under a camera in a 3-D scene.

        Args:
            path (str): The entity path, as for [`points`][caliper.Scene.points].
            class_ids (Tensor | ndarray): Integer class ids `(H, W)`, at most 8,192 pixels on a side.
            opacity (float): From 0 to 1.
            static (bool): Copy the batch once at the call and retain it for every viewer.
            rate (float | None): Snapshots per second for this batch. `None` takes the rate of the
                scene.

        Returns:
            bool: `True` if a route took a snapshot, `False` if every route skipped it.

        Raises:
            TypeError: When `path` is not a string, `static` is not a bool, or an argument has the
                wrong type.
            ValueError: When `path` is not an entity path, `class_ids` does not hold integers or is not
                `(H, W)`, is over 8,192 pixels on a side, `opacity` is outside 0 to 1, the entity
                cannot hold an image, or the scene is at its limit of 1,024 entities or 2,048 batches.
        """
        st = self._s
        _check_path(path)
        iv = _check_static_rate(static, rate)
        _check_holds(st, path, _wire.PART_IMAGE)
        torch = _torch()
        t = _array(class_ids, "class_ids", "any")
        if t.dtype.is_floating_point or t.dtype.is_complex or t.dtype == torch.bool:
            raise ValueError(f"class_ids must hold integers, got {t.dtype}")
        _check_side(t, "class_ids", lambda x: x.ndim == 2)
        params = {"form": _wire.FORM_SEGMENTATION, "opacity": _check_opacity(opacity)}
        spec = _Spec(_wire.PART_IMAGE, None, None, None, 0, None, None, params,
                     extra={"pixels": t}, segmentation=True)
        return _log(st, path, spec, static, iv)

    # -- cameras, entity transforms, the class table, clears ----------------------
    def camera(self, path, *, width, height, focal=None, fov=None, principal=None,
               convention="rdf", plane_distance=None, static=False) -> bool:
        """Log a pinhole camera at entity `path`.

        The entity transform of `path` poses the camera ([`transform`][caliper.Scene.transform]). The
        entity holds no primitive, the root holds no camera, and a camera is never under another. Its
        children live in its pixel space, where images and 2-D points, lines, arrows and boxes sit.
        The producer keeps the camera whether or not a viewer is attached, and the rate limit never
        drops it.

        Args:
            path (str): The entity path of the camera, not the root.
            width (int): Image width in pixels, from 1 to 8,192.
            height (int): Image height in pixels, from 1 to 8,192.
            focal (float | tuple[float, float] | None): `fx` and `fy` in pixels, or one value for both.
                Give exactly one of `focal` and `fov`.
            fov (float | None): The vertical field of view in degrees, between 0 and 180, which sets
                `fx = fy`.
            principal (tuple[float, float] | None): `(cx, cy)` in pixels. `None` is the image centre.
            convention (str): `"rdf"` (x right, y down, z forward) or `"rub"` (x right, y up, looking
                along -z).
            plane_distance (float | None): How far in front of the camera its image plane is drawn, in
                scene units, above 0.
            static (bool): Retain the camera as part of the scene setup, which a later `clear` removes
                only when it is static too.

        Returns:
            bool: Always `True`.

        Raises:
            TypeError: When `path` is not a string, `static` is not a bool, `width` or `height` is not
                an int, or `focal` or `principal` has the wrong type.
            ValueError: When `path` is not an entity path or is the root, the entity holds primitives
                or lies under a camera, `width` or `height` is outside 1 to 8,192, both or neither of
                `focal` and `fov` are given, `fov`, `focal`, `principal` or `plane_distance` is out of
                range, `convention` is unknown, or the scene is at its limit of 1,024 entities or
                2,048 batches.
        """
        st = self._s
        _check_path(path)
        _check_static(static)
        _check_holds(st, path, _wire.PART_CAMERA)
        for name, v in (("width", width), ("height", height)):
            if isinstance(v, bool) or not isinstance(v, int):
                raise TypeError(f"{name} must be an int, got {v!r}")
            if not 1 <= v <= _wire.MAX_IMAGE_SIDE:
                raise ValueError(f"{name} is 1 to {_wire.MAX_IMAGE_SIDE} pixels, got {v}")
        if (focal is None) == (fov is None):
            raise ValueError("give exactly one of focal and fov")
        if fov is not None:
            if not _real(fov) or not (math.isfinite(fov) and 0 < fov < 180):
                raise ValueError(f"fov is the vertical field of view, between 0 and 180 degrees, "
                                 f"got {fov!r}")
            fx = fy = (height / 2.0) / math.tan(math.radians(fov) / 2.0)
        else:
            pair = (focal, focal) if _real(focal) else tuple(focal) if isinstance(
                focal, (list, tuple)) else None
            if pair is None or len(pair) != 2 or not all(_real(x) for x in pair):
                raise TypeError(f"focal is one number or a pair (fx, fy), got {focal!r}")
            if not all(math.isfinite(x) and x > 0 for x in pair):
                raise ValueError(f"focal lengths are above 0, got {focal!r}")
            fx, fy = (float(x) for x in pair)
        if principal is None:
            cx, cy = width / 2.0, height / 2.0
        else:
            if not isinstance(principal, (list, tuple)) or len(principal) != 2 or \
                    not all(_real(x) for x in principal):
                raise TypeError(f"principal is a pair (cx, cy), got {principal!r}")
            if not all(math.isfinite(x) for x in principal):
                raise ValueError(f"principal must be finite, got {principal!r}")
            cx, cy = (float(x) for x in principal)
        if convention not in (_wire.CONVENTION_RDF, _wire.CONVENTION_RUB):
            raise ValueError(f"convention is 'rdf' or 'rub', got {convention!r}")
        params = {"fx": float(fx), "fy": float(fy), "cx": cx, "cy": cy, "width": width,
                  "height": height, "convention": convention}
        if plane_distance is not None:
            if not _real(plane_distance) or not (math.isfinite(plane_distance) and
                                                  plane_distance > 0):
                raise ValueError(f"plane_distance must be above 0, got {plane_distance!r}")
            params["plane_distance"] = float(plane_distance)
        _live(st)
        _ensure_routes(st)
        with st.lock:
            b = st.retain_camera(path, static, params)
            for sr in _watching(st, auto=False):
                sr.queue(b)
            st.count("cameras")
        return True

    def transform(self, path, *, translation=None, rotation=None, scale=None, matrix=None,
                  static=False) -> bool:
        """Set the entity transform of `path`, mapping its space into the space of its parent.

        The parts `translation`, `rotation` and `scale` are applied as T R S. Or give `matrix`, which
        excludes the parts. Each is numbers, an array or a tensor on any device; the transform of
        tensors is composed on their device and the transform of numbers on the host. A call with none
        of them resets the transform to the identity. The producer keeps the transform whether or not a
        viewer is attached, and the rate limit never drops it.

        Args:
            path (str): The entity path, not the root.
            translation (Sequence[float] | Tensor | None): 3 numbers in 3-D, 2 in 2-D and under a
                camera.
            rotation (Sequence[float] | Tensor | None): In 3-D a quaternion x y z w, normalized by the
                call. In 2-D and under a camera one angle in radians.
            scale (float | Sequence[float] | Tensor | None): 1 number for all axes, or one per axis
                (3 in 3-D, 2 in 2-D and under a camera).
            matrix (Sequence | Tensor | None): A `(4, 4)` matrix in the usual row and column sense.
            static (bool): Retain the transform as part of the scene setup, which a later `clear`
                removes only when it is static too.

        Returns:
            bool: Always `True`.

        Raises:
            TypeError: When `path` is not a string, `static` is not a bool, or a part is not numbers,
                an array or a tensor.
            ValueError: When `path` is not an entity path or is the root, `matrix` is given together
                with a part, a part or `matrix` has the wrong size or holds a type that is not a
                number, or the scene is at its limit of 1,024 entities.
        """
        st = self._s
        _check_path(path)
        _check_static(static)
        if path == "":
            raise ValueError("the root holds no entity transform: it is the scene's own space")
        d = st.dims_at(path)
        if matrix is not None and (translation is not None or rotation is not None or
                                   scale is not None):
            raise ValueError("matrix excludes translation, rotation and scale")
        m, events = _compose(d, translation, rotation, scale, matrix)
        _live(st)
        _ensure_routes(st)
        with st.lock:
            tr = st.retain_transform(path, static, m, events)
            for sr in _watching(st, auto=False):
                sr.queue(tr)
            st.count("transforms")
        return True

    def classes(self, table, *, static=True) -> bool:
        """Replace the class table of the scene.

        Points and boxes with `class_ids` and segmentation images are colored by it. An id without a
        color takes color `id % 16` of the categorical palette. The producer keeps the table whether or
        not a viewer is attached, and the rate limit never drops it.

        Args:
            table (dict): Maps a class id, an int from 0 to 65,535, to a label (at most 63 bytes), or to
                `(label, color)`. A color is 3 or 4 integers from 0 to 255 or floats from 0 to 1. At
                most 4,096 entries.
            static (bool): Retain the table as part of the scene setup, which is the default.

        Returns:
            bool: Always `True`.

        Raises:
            TypeError: When `table` is not a dict, `static` is not a bool, or a class id is not an int
                or a value is neither a label nor `(label, color)`.
            ValueError: When the table has more than 4,096 classes, a class id is outside 0 to 65,535,
                a label is over 63 bytes, or a color is not 3 or 4 numbers in range.
        """
        st = self._s
        _check_static(static)
        if not isinstance(table, dict):
            raise TypeError(f"table must be a dict of class id to a label or (label, colour), "
                            f"got {type(table).__name__}")
        if len(table) > _wire.MAX_CLASSES:
            raise ValueError(f"{len(table)} classes, more than {_wire.MAX_CLASSES}")
        out = []
        for cid, v in table.items():
            if isinstance(cid, bool) or not isinstance(cid, int):
                raise TypeError(f"a class id is an int, got {cid!r}")
            if not 0 <= cid <= _wire.MAX_CLASS_ID:
                raise ValueError(f"a class id is 0 to {_wire.MAX_CLASS_ID}, got {cid}")
            if isinstance(v, str):
                label, color = v, None
            elif isinstance(v, (tuple, list)) and len(v) == 2 and isinstance(v[0], str):
                label, color = v[0], _one_colour(v[1])
            else:
                raise TypeError(f"class {cid}: a label or (label, colour), got {v!r}")
            if len(label.encode("utf-8")) > _wire.NAME_MAX:
                raise ValueError(f"class {cid}: a label is at most {_wire.NAME_MAX} bytes")
            if color is None:
                color = list(PALETTE[cid % 16]) + [255]
            out.append({"id": cid, "label": label, "color": color})
        out.sort(key=lambda e: e["id"])
        _live(st)
        _ensure_routes(st)
        with st.lock:
            k = st.retain_classes(static, out)
            for sr in _watching(st, auto=False):
                sr.queue(k)
            st.count("classes")
        return True

    def clear(self, path="", *, recursive=False, static=False) -> bool:
        """Clear entity `path`: its primitives, camera and entity transform.

        With `recursive`, the subtree of `path` is cleared too, and `clear("", recursive=True)` empties
        the live data of the scene. Static parts stay unless the clear is static too. A later log at
        the path brings a part back. The clear applies at once to what the producer keeps, and the rate
        limit never drops it.

        Args:
            path (str): The entity path. The empty string is the root.
            recursive (bool): Also clear the subtree.
            static (bool): Also clear static parts.

        Returns:
            bool: Always `True`.

        Raises:
            TypeError: When `path` is not a string, or `recursive` or `static` is not a bool.
            ValueError: When `path` is not an entity path.
        """
        st = self._s
        _check_path(path)
        _check_static(static)
        if not isinstance(recursive, bool):
            raise TypeError(f"recursive must be True or False, got {recursive!r}")
        _live(st)
        _ensure_routes(st)
        with st.lock:
            c = Clear(st.name, st.next_seq(), time.monotonic_ns(), path, recursive, static)
            st.apply_clear(c)
            for sr in _watching(st, auto=False):
                sr.queue(c)
            st.count("clears")
        return True


def _log(st: SceneState, path: str, spec: _Spec, static: bool, iv) -> bool:
    _live(st)
    nbytes = _frame_bytes(spec)
    if nbytes > _wire.MAX_UPDATE_BYTES:
        raise ValueError(f"this batch needs {nbytes} bytes, more than the "
                         f"{_wire.MAX_UPDATE_BYTES >> 20} MiB of a scene batch")
    _check_resource_limits(spec)
    key = (path, spec.part)
    _ensure_routes(st)
    with st.lock:
        st.admit(path, spec.part)
        if not static:
            if not _watching(st, auto=False):
                st.count("unwatched")
                return False
            if not st.take_interval(key, iv, time.perf_counter(), _run_step()):
                return False
    b = _snapshot(st, path, spec, static)
    b.step = _run_step()
    _ensure_routes(st)
    with st.lock:
        b.seq = st.next_seq()
        b.by_pass = _programs._OUTPUT_DRAINING   # a call of the script follows its own rate instead
        if static:
            st.retain_batch(b)
        for sr in _watching(st, auto=False):
            sr.queue(b)
        st.count("taken")
    return True


def _run_step():
    from ._net_ring import _run_step as run_step
    return run_step()

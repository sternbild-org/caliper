"""Send snapshots and series values and register model watches."""

from __future__ import annotations

import time

import caliper
from caliper import _controls, _programs
from caliper._convert import (
    check_range,
    plan_histogram,
    plan_points,
    plan_series,
    plan_show,
)
from caliper._data_view_calls import (
    _cmap,
    _dv_hist_call,
    _dv_points_call,
    _dv_show_call,
    _name_ok,
)
from caliper._ring import KIND_SERIES, LOCK, rate_interval
from caliper._route_registry import ROUTES as _ROUTES
from caliper._snapshot_dispatch import _after, _dispatch, _route_attached, _sync_result


def show(t, name: str = "tensor", cmap="viridis", vmin=None, vmax=None, rate=None, *,
         dims=None, data_view=None, items=None, _raw: bool = False):
    """Show or update view `name` with tensor `t` as a heatmap or an RGBA image.

    A [local session](zero-copy-tensors.md#linux-cuda-session) can write a snapshot
    directly into a shared slot on the source device. The call does not wait for the device
    ([Non-Blocking Training](network-streaming.md#non-blocking-training)). With `dims` or `data_view`,
    the view shows a data view of `t` instead of the layouts below
    ([Data Views](data-view-calls.md#data-views)). In a paused run the view can show an earlier
    step ([Views of a Held Run](tensor-views.md#views-of-a-held-run)).

    | Input | Shown as |
    |---|---|
    | 0-D or 1-D | A 1xN heatmap strip |
    | 2-D `(H, W)` | Heatmap (cast to float32 in the copy kernel) |
    | `(H, W, 3)` or `(H, W, 4)` | RGBA image |
    | `(1, H, W)` | Heatmap |
    | `(3, H, W)` or `(4, H, W)` | RGBA image |
    | `(C, H, W)`, any other C | Channel mosaic heatmap: ceil(sqrt(C)) columns, empty cells NaN, range over all channels |
    | `(N, C, H, W)` | Item 0, then as above |
    | More than 4 dims | Leading dims stacked as channels, `(-1, H, W)` |

    A 3-D tensor whose last dimension is 3 or 4 is read as `(H, W, C)` if it is uint8 or its first
    dimension is not 1, 3 or 4. Otherwise it is read as `(C, H, W)`.

    Image values follow these rules: uint8 stays as it is, floating point is clamped to [0, 1] and
    scaled to 255, and other integers are clamped to 0..255. A missing alpha channel is 255.
    Booleans
    become float32 (uint8 for an image), and complex tensors become their magnitude. With autoscale,
    a non-finite range keeps the last finite one, and a flat range widens by +-0.5. NaN values draw
    as colormap index 0.

    Args:
        t (torch.Tensor): The tensor, in one of the layouts above.
        name (str): View id. The same name updates the view in place. Non-empty, with no `##`.
        cmap (str | int): Any colormap name (case-insensitive) or index in [`CMAPS`][caliper.CMAPS].
        vmin (float | None): Fixed lower end of the colormap range. `None` takes that end from the
            finite values of the data. Each end is independent, and both must be finite.
        vmax (float | None): Fixed upper end of the colormap range, as for `vmin`.
        rate (float | None): Snapshots per second for this view ([Rate Limit][rate-limit]).
        dims (Sequence[str] | None): One name for each dimension of `t`, or for an image all but
            the color one ([Data Views](data-view-calls.md#data-views)).
        data_view (dict | None): The default data view of the view, in the form of
            [`set_data_view`][caliper.set_data_view].
        items (str | dict | None): The item space of the rows, as a name or as `{dim: space}`, for
            linked selection. See [`items`][caliper.items].

    Returns:
        bool | ShowStats: `True` if a route took a snapshot. `False` when the call was rate
            limited, all slots were busy or nothing is attached. A [`ShowStats`][caliper.ShowStats]
            in the synchronous offscreen mode.

    Raises:
        ValueError: When `name` is empty or holds `##`, when `cmap` is unknown, when `vmin` or
            `vmax` is not finite, or when `rate` is negative or NaN.
        DataViewError: When `data_view` does not fit `t`.
    """
    _name_ok(name)
    if items is not None:
        caliper._CTL.view_items_call(name, "heatmap", items)
    cm = _cmap(cmap)
    if vmin is not None or vmax is not None:
        check_range(vmin, vmax)
    named = dims is not None or data_view is not None
    args = ((_dv_show_call, t, cm, vmin, vmax, (_raw, name, dims, data_view)) if named
            else (plan_show, t, cm, vmin, vmax, _raw))
    for r in _ROUTES.current() or _ROUTES.auto_routes():
        if _route_attached(r, name):
            break
    else:
        return False
    return _dispatch(name, rate, *args, named=named)


def _points_plan(z, labels, classes, cm, rng):
    return plan_points(z, labels, classes, cm, rng[0], rng[1])


def points(z, labels=None, name: str = "points", classes=None, cmap="viridis", vmin=None,
           vmax=None, rate=None, *, dims=None, data_view=None, items=None):
    """Show or update view `name` as a scatter of the points `z`.

    `z` is `(N, 2)` (pan and zoom) or `(N, 3)` (orbit). N must be at least 1.
    The snapshot plan casts the data to float32 and computes the bounding box for auto-fit.
    A [local session](zero-copy-tensors.md#linux-cuda-session) keeps the points on the
    device when it can write shared slots. The call does not wait for the device
    ([Non-Blocking Training](network-streaming.md#non-blocking-training)).
    With `dims` or `data_view`, `z` is a source of data views and `labels` follows its kept dimension. Above
    the point budget, points and labels are sampled with a stride. See
    [Data Views](data-view-calls.md#data-views). In a paused run the view can show an earlier
    step ([Views of a Held Run](tensor-views.md#views-of-a-held-run)).

    Args:
        z (torch.Tensor): The points, `(N, 2)` or `(N, 3)`. With `dims`, one more leading
            dimension per name.
        labels (torch.Tensor | None): Per-point labels or values, shape `(N,)`, on the device of `z`
            or on the host, also with `dims` or `data_view`. An asynchronous upload uses a
            private copy of host labels. The caller can reuse the original tensor immediately.
            `None` draws one flat color.
        name (str): View id. The same name updates the view in place.
        classes (int | None): K categorical labels 0..K-1, drawn with a fixed 16-color palette
            (label L gets color L mod 16). Needs `labels`.
        cmap (str | int): Without `classes`, labels are colormapped as for [`show`][caliper.show].
        vmin (float | None): Lower end of the label range. Without `classes`, `None` autoscales
            as for `show`.
        vmax (float | None): Upper end of the label range, as for `vmin`.
        rate (float | None): Snapshots per second for this view ([Rate Limit][rate-limit]).
        dims (Sequence[str] | None): One name for each dimension of `z` but the last, ending with
            the point dimension.
        data_view (dict | None): The default data view of the view.
        items (str | dict | None): The item space of the points, as a name or as `{dim: space}`,
            for linked selection. See [`items`][caliper.items].

    Returns:
        bool | ShowStats: As for [`show`][caliper.show].

    Raises:
        ValueError: When `z` has a wrong shape, when the label count is not N, when `labels` is
            on a device other than the device of `z` or the CPU, when `classes` is below 1 or above
            2147483647 (the largest 32-bit signed integer), or when `classes` is given without
            `labels`.
        DataViewError: When `data_view` does not fit `z`.
    """
    _name_ok(name)
    if items is not None:
        caliper._CTL.view_items_call(name, "points", items)
    cm = _cmap(cmap)
    if vmin is not None or vmax is not None:
        check_range(vmin, vmax)
    named = dims is not None or data_view is not None
    args = ((_dv_points_call, z, labels, classes, cm, (vmin, vmax, name, dims, data_view)) if named
            else (_points_plan, z, labels, classes, cm, (vmin, vmax)))
    for r in _ROUTES.current() or _ROUTES.auto_routes():
        if _route_attached(r, name):
            break
    else:
        return False
    return _dispatch(name, rate, *args, named=named)


def _hist_plan(t, bins, _c, _d, _e):
    return plan_histogram(t, bins)


def histogram(t, name: str = "histogram", bins: int = 64, rate=None, *, dims=None,
              data_view=None):
    """Show or update view `name` as the bin counts of every element of `t` over its [min, max].

    The tensor is flattened and cast to float32, and it needs at least one element. The range comes
    from a GPU `aminmax`. Constant data uses [v - 1, v + 1] as `torch.histc` does, and NaN values
    fall into bin 0.

    Accelerator slots use `index_add_` on the device. On the CPU the plan uses
    `torch.histc`. With `dims` or
    `data_view`, the histogram bins the data view of `t`. See
    [Data Views](data-view-calls.md#data-views). In a paused run the view can show an earlier
    step ([Views of a Held Run](tensor-views.md#views-of-a-held-run)).

    Args:
        t (torch.Tensor): The tensor.
        name (str): View id. The same name updates the view in place.
        bins (int): Number of bins, in 1..65536.
        rate (float | None): Snapshots per second for this view ([Rate Limit][rate-limit]).
        dims (Sequence[str] | None): One name for each dimension of `t`.
        data_view (dict | None): The default data view of the view.

    Returns:
        bool | ShowStats: As for [`show`][caliper.show].

    Raises:
        ValueError: When `bins` is outside 1..65536 or `t` is empty.
        DataViewError: When `data_view` does not fit `t`.
    """
    _name_ok(name)
    named = dims is not None or data_view is not None
    args = ((_dv_hist_call, t, bins, name, dims, data_view) if named
            else (_hist_plan, t, bins, None, None, None))
    for r in _ROUTES.current() or _ROUTES.auto_routes():
        if _route_attached(r, name):
            break
    else:
        return False
    return _dispatch(name, rate, *args, named=named)


def series(value, name: str = "series", rate=None, *, items=None):
    """Append `value` to the series `name`.

    The value is a Python `int` or `float`, a 0-d tensor, or a tensor of several values. Pass
    `loss.detach()`, not `loss.item()`, to avoid a GPU sync. A tensor of several values is
    flattened, and more than 4096 values keep the last 4096.

    The series is a ring of the last [`SERIES_CAPACITY`][caliper.SERIES_CAPACITY] (4096) float32
    values on the device of the value. A CPU series that later receives device values moves to the
    device with one host-to-device copy of its history. The x axis is the append index. Values
    offered while nothing is attached are not recorded. Every call appends on every attached route,
    and the view is republished at most `rate` times per second ([Rate Limit][rate-limit]).

    Args:
        value (float | torch.Tensor): The value or values to append.
        name (str): View id. The same name appends to the same series.
        rate (float | None): Republications per second for this view.
        items (str | None): The item space that the series index numbers, for linked selection.
            A series has no dims, so this is a name only. See [`items`][caliper.items].

    Returns:
        bool | ShowStats: As for [`show`][caliper.show]. A series also returns `True` when a
            server of [`serve`][caliper.serve] recorded the value.

    Raises:
        ValueError: When `value` is an empty tensor or `name` is invalid.
    """
    _name_ok(name)
    if items is not None:
        caliper._CTL.view_items_call(name, "series", items)
    tap = _ROUTES.series_tap()               # caliper.serve() keeps every value for late viewers
    tapped = tap is not None and tap(name, value)
    for r in _ROUTES.current() or _ROUTES.auto_routes():
        if r.transport.attached() and not getattr(r, "taps_series", False):
            break
    else:
        return tapped
    now = time.perf_counter()
    taken = tapped
    sync = None
    with LOCK:
        sp = None
        for r in _ROUTES.current():
            if not r.transport.attached() or getattr(r, "taps_series", False):
                continue
            if sp is None:
                sp = plan_series(value)
            ring = r.ring
            iv = ring.default_interval if rate is None else rate_interval(rate)
            if ring.append(name, sp, now, iv):
                taken = True
                if r.sync:
                    sync = r
        if sync is not None:
            sync.complete(name)
            res = _sync_result(sync, name, KIND_SERIES, now)
    _after(_ROUTES.window())
    return res if sync is not None else taken


def watch(model, optimizer=None, *, activations: bool = True, gradients: bool = False,
          every: int = 1, include=None, rate=None, groups=True, scene: bool = True,
          pace: float = _controls._DEFAULT_WATCH_PACE):
    """Hook a module so that `show` displays its outputs and gradients, and with an optimizer, the run.

    The call returns a [`WatchHandle`][caliper._watch.WatchHandle]. The root module is labeled with
    its class name in lower case.

    ```python
    caliper.watch(model, optimizer)
    for x, y in loader:
        loss = loss_fn(model(x), y)
        optimizer.zero_grad()
        loss.backward()
        optimizer.step()
    ```

    With an optimizer, `watch()` also does these things:

    1. It starts the stream server with [`serve`][caliper.serve] when no server runs, so that
       Caliper App can attach with control. The shared-memory session does not open, so no view
       appears twice in the app.
    2. It makes each `optimizer.step()` the checkpoint of the run, through a step pre-hook that
       calls [`step`][caliper.step]. Pending parameter values apply and queued actions run there,
       and a pause holds the run there, before the weights change. A script that passes an
       optimizer does not also call `caliper.step()`.
    3. It registers the parameter `lr` and publishes the series `loss` and `lr` and the scene
       `model`.

    In a managed run, which the model runner of Caliper App starts with the environment variable
    `CALIPER_RUN_DIR` set, `watch()` also starts the server when it is not started. It loads the
    checkpoint of `CALIPER_RUN_RESUME` into the model and the optimizer before the first step and
    continues the step count. It applies the values of `CALIPER_RUN_PARAMS` and of the checkpoint
    when each parameter is registered. It registers the actions `caliper.checkpoint`, which saves
    the model, the optimizer, the step and the parameter values to `<run dir>/checkpoint-<step>.pt`
    and returns the path, and `caliper.stop`, which ends the script with exit code 0 at its next
    checkpoint, before the weights change. Last, it writes the stream link into
    `CALIPER_RUN_LINK_FILE`. Without an optimizer, each forward pass of the model is the checkpoint.
    See [Managed Runs](../agents/managed-runs.md).

    | Name | Kind | Content |
    |---|---|---|
    | `loss` | Series | The last 0-d tensor that `backward()` ran on before each step, or inside the closure of `optimizer.step(closure)` |
    | `lr` | Series | The learning rate that parameter group 0 used at each step |
    | `lr` | Parameter | A number on a log scale, from the start rate of group 0 divided by 1,000 to the start rate multiplied by 10 |
    | `model` | Scene | The entity `modules`: one box for each module of `WatchHandle.modules`, along +y in that order |

    A new value of `lr` applies to the next optimizer step, and every parameter group moves by the
    same factor, so the ratios between the groups stay. Without a learning rate scheduler, the new
    rates stay in `optimizer.param_groups`. With a torch scheduler, the value scales the
    scheduler's schedule from that step on: before each step the hook multiplies the scheduled
    rates by the factor, and after the step it puts them back, so the scheduler neither undoes nor
    compounds the change. `optimizer.param_groups` and `scheduler.get_last_lr()` then show the
    scheduled rates, and the series `lr` shows the rate that each step used.

    The size of a box shows the parameter count of its module, and its color the mean absolute
    value of the module's last output, computed at most 10 times a second and only while a viewer
    watches the scene. The row id of a box is the index of its module in `WatchHandle.modules`,
    so a pick on a box names the module, and each box has the module's name as its label.

    The grouped views are heatmaps with [data views](data-view-calls.md#data-views). Their sources
    are the selected modules or their parameters, so one widget can switch between layers. The same
    hooks feed them, so `watch()` adds no hook for them.

    | View | Sources | Dims | Default data view |
    |---|---|---|---|
    | `weights` | `<module>.<param>`, every parameter with 2 or more dims | `out`, `in` (higher-rank weights reshaped to `(out, -1)`) | The first source, whole |
    | `activations` | `<module>`, with `activations=True` | From the rank: `batch`, `feature`, or `batch`, `position`, `feature`, or `batch`, `channel`, `height`, `width`, or `batch`, `channel`, `length` for a 1-D convolution | The first module, its leading dims at index 0 |
    | `gradients` | `<module>.<param>`, with `gradients=True`, as the `.grad` views | As `weights` | The first source, whole |

    The weights and gradients have the same two dims, so `{"source": "fc2.weight"}` alone switches
    between them. Activations of different ranks have different dims. A request for another module
    must name its own `index`, and `{}` for a 2-D output.

    `weights` takes a snapshot when its module runs forward and on [`update`][caliper.update]. With
    `activations=False`, it takes the snapshot after its gradient accumulates. A source does tensor
    work only when a route needs it. The window and the session need the source of the default data
    view, and a server needs the sources that its subscriptions select. The hook of any other source
    records the shape and returns.

    A view has at most 64 sources, so a group keeps the first 64. Sources with names longer than 63
    bytes are left out, each with a `RuntimeWarning`.

    Args:
        model (torch.nn.Module): The module to hook.
        optimizer (torch.optim.Optimizer | None): The optimizer of the run. `None` watches the
            module only, as above.
        activations (bool): A forward hook per selected module shows its output as `<module>.act`.
            A tuple output gives its first tensor. Only floating-point, non-empty tensors show.
            `(N, C, H, W)` outputs show item 0 as a channel mosaic, and `(N, F)` outputs show a
            heatmap.
        gradients (bool): Each selected module shows the gradient of its own parameters that have 2
            or more dims and `requires_grad`, as `<module>.<param>.grad` with colormap rdbu.
            Higher-rank weights are reshaped to `(out, -1)`.
        every (int): Show 1 of every N hook calls (per hook). Must be at least 1.
        include (str | Sequence[str] | Callable[[str, torch.nn.Module], bool] | None): `None`
            selects leaf modules. Strings are `fnmatch` patterns over `named_modules()` names. A
            callable is `predicate(name, module) -> bool`.
        rate (float | None): Passed to `show`.
        groups (bool | str): Also offer the grouped views above. A string prefixes their names with
            `<string>.`, and `False` offers none.
        scene (bool): With an optimizer, also publish the scene `model`. Without one, it does
            nothing.
        pace (float): With an optimizer, hold each checkpoint for this many seconds before the
            weights change, in place of a `time.sleep` in the training loop. During the hold the
            run serves model evaluations, actions and new parameter values as it does in a pause,
            so a viewer gets its reply without waiting for the next step. A pause that arrives ends
            the hold. `0`, the default, holds nothing. While a pass of the views and GPU programs
            takes at most 2 % of the pace, each step publishes their data, so a viewer keeps every step.
            Above that share, the passes are N steps or more apart, where N, the number of steps
            from one pass to the next, grows with the cost of a pass. A due pass can wait up to
            N - 1 steps for a step at which an offered view that the script updates at a steady
            interval updates, and the view whose last kept update is the oldest decides that step.
            A view counts while its last two updates give an interval, and it stops at the first
            pass placed for it that misses its update, until two new updates give an interval again.

    Returns:
        WatchHandle: The handle of the hooks. Its `remove()` takes them off, with the parameter
            `lr`.

    Raises:
        TypeError: When `model` is not a `torch.nn.Module`, or `optimizer` is not an optimizer.
        ValueError: When `every` is below 1, or `pace` is negative, not finite, or set without an
            optimizer.
    """
    from . import _net_programs
    from ._watch import watch as _w

    class InferenceCapabilities:
        active = True

        def remove(self):
            if self.active:
                self.active = False
                _net_programs.disable()

    capabilities = None
    h = None
    if optimizer is None:
        _net_programs.enable()
        capabilities = InferenceCapabilities()
    try:
        h = _w(model, optimizer, activations=activations, gradients=gradients, every=every,
               include=include, rate=rate, groups=groups, scene=scene, pace=pace)
        if capabilities is not None:
            h._handles.append(capabilities)
        _programs.attach(model, optimizer, h)
        _controls.CONTROLS.interventions_on(model, h)
    except BaseException:
        if h is not None:
            h.remove()
        elif capabilities is not None:
            capabilities.remove()
        raise
    return h

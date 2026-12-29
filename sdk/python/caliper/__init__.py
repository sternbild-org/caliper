"""caliper: live tensor views from a normal PyTorch script.

    import caliper
    for step in range(steps):
        ...train...
        caliper.show(model.fc1.weight, name="fc1.weight")   # heatmap, returns at once
        caliper.points(z, labels=y, classes=10)              # embedding scatter
        caliper.series(loss)                                 # loss curve
        caliper.histogram(model.fc1.weight.grad)             # value distribution
    caliper.spin()                                           # optional: keep it on screen

ONE set of calls, routed by context (training code never changes):

* Attach to the app (primary). The script's first call opens a local live
  session (shared memory + a session file, caliper.live). Caliper App or
  caliper-viewer attaches to it; with no viewer attached a call returns after
  a check, no snapshot, no GPU work.
* Own window. ``caliper.window()`` opens a Caliper window in this process (a
  render thread repaints it); ``caliper.run(train)`` runs ``train`` on a worker
  thread so the main thread can keep the window interactive (macOS delivers
  input only to the main thread). ``caliper.offscreen()`` is the synchronous
  test mode (every call applied and readable at once).
* Every active transport receives each call; with none attached a call is a
  near no-op.

A snapshot is a few torch ops queued on the tensor's own device (rate limited per
view, default 60 Hz). They write into a slot of shared memory or, for the network
route, into pinned host memory. The call does not wait for these ops or for a viewer.
The page docs/python/network-streaming.md lists the only cases in which a view call
can wait for the device (Non-Blocking Training).

Importing this package does not touch GLFW, AppKit, graphics drivers or torch; the native
extension loads on first use.
"""
from __future__ import annotations

import atexit
import os
from typing import TYPE_CHECKING

from . import _env_gen

# A process that the app's model runner started ends when the app ends, also when the app crashes
# before the script calls watch() or param(). Without CALIPER_RUN_APP_PID nothing of this loads.
if os.environ.get(_env_gen.CALIPER_RUN_APP_PID):
    from . import _managed
    _managed.watch_parent()

from ._convert import CMAPS, SERIES_CAPACITY
from ._dataview import DataViewError
from ._ring import DEFAULT_RATE_HZ, LOCK as LOCK
from ._route_registry import ROUTES as _ROUTES
from ._route_registry import _attach_transport as _attach_transport, _detach_transport as _detach_transport
from ._process_end import _close_details, _exit, _stop_details
from ._process_end import _terminate as _terminate, _update_sigterm as _update_sigterm
from ._snapshot_dispatch import ShowStats, _route_attached as _route_attached
from ._final_reads import _send_final_reads as _send_final_reads
from ._data_view_calls import _name_ok as _name_ok
from ._data_view_calls import data_view, offer, set_data_view, update
from ._data_view_calls import _dv_hook as _dv_hook, _dv_points_plan as _dv_points_plan, _list_offered as _list_offered
from ._window_calls import (colormap_lut, frame, live_pause, live_paused, live_view_info, live_view_readback,
                            live_view_values, log_lines, offscreen, read_pixels, render, run, view_count,
                            view_info, view_readback, view_remove, window)
from ._window_calls import _load_native, _native_core as _native_core
from ._route_calls import _SessionUnavailable as _SessionUnavailable
from ._route_calls import close, flush, remove, session, spin, stats
from ._server_calls import connect, serve, widget
from ._versions_gen import PYTHON_PACKAGE

if TYPE_CHECKING:
    # Scene is imported on first use (__getattr__ below); this names it for type checkers and the API reference.
    from ._scene import Scene

__all__ = [
    "show", "points", "series", "histogram", "watch", "window", "offscreen", "session", "run",
    "spin", "flush", "close", "remove", "stats", "render", "frame", "read_pixels",
    "view_info", "view_readback", "view_remove", "view_count", "colormap_lut", "log_lines",
    "live_view_info", "live_view_values", "live_view_readback", "live_pause", "live_paused",
    "ShowStats", "CMAPS", "SERIES_CAPACITY", "DEFAULT_RATE_HZ",
]
__version__ = PYTHON_PACKAGE

def __getattr__(name):
    if name == "Scene":                          # scenes: imported on first use
        from ._scene import Scene
        return Scene
    if name in ("HAVE_VIEWS", "HAVE_LIVE_VIEWS", "VIEW_FLAG_RAW", "VIEW_FLAG_WAIT_GPU",
                "EMBED_API_VERSION", "HEATMAP_IMAGE_VIA_LIVE_APPLY"):
        return getattr(_load_native(), name)
    raise AttributeError(f"module 'caliper' has no attribute {name!r}")


# ---------------------------------------------------------------------------
# the calls
# ---------------------------------------------------------------------------
# ---------------------------------------------------------------------------
# data views: which data travels (a slice, selection, projection or
# aggregation of a tensor, computed on its device; see caliper._dataview)
# ---------------------------------------------------------------------------
__all__ += ["offer", "update", "data_view", "set_data_view", "DataViewError"]

# ---------------------------------------------------------------------------
# transports
# ---------------------------------------------------------------------------
# ---------------------------------------------------------------------------
# readback and compatibility (the in-process core)
# ---------------------------------------------------------------------------
atexit.register(_close_details)


atexit.register(_exit)


# ---------------------------------------------------------------------------
# notebook widget (the notebook extra: pip install 'caliper[notebook]')
# ---------------------------------------------------------------------------
__all__ += ["widget"]


# ---------------------------------------------------------------------------
# network stream (caliper.serve: wire protocol v3 over a WebSocket on 127.0.0.1)
# ---------------------------------------------------------------------------
__all__ += ["serve"]


__all__ += ["connect"]


# ---------------------------------------------------------------------------
# controls of the running script and linked selection (wire protocol 3.1;
# caliper._controls holds the state and the seam its transports attach to)
# ---------------------------------------------------------------------------
__all__ += ["step", "finish", "pause", "param", "action", "items", "controls", "Param", "Action",
            "ItemSpace"]
from . import _controls                                        # noqa: E402
from . import _programs                                        # noqa: E402
from ._controls_selection import ItemSpace                    # noqa: E402
from ._controls_types import Action, Param                       # noqa: E402
from ._stream_calls import histogram, points, series, show, watch  # noqa: E402
_CTL = _controls.CONTROLS

atexit.register(_stop_details)

from ._control_calls import _before_step, action, controls, finish, items, param, pause, step  # noqa: E402


# ---------------------------------------------------------------------------
# scenes (the scenes subset of wire protocol 3.2, draft; caliper._scene)
# ---------------------------------------------------------------------------
__all__ += ["scene", "Scene"]


def scene(name: str = "scene", *, space: str = "3d", up=None, units: str = "m", rate=None,
          data_view=None, view_camera=None) -> "Scene":
    """Make or fetch the scene `name`, a tree of entities that every viewer of the network route draws.

    A scene holds entities, named by entity paths such as `"world/cloud"`. Each entity holds
    batches of points, lines, arrows, boxes, a mesh or an image, or a pinhole camera, and an entity
    transform places it. The space is 3-D or 2-D, fixed when the scene is made. Log to the returned
    [`Scene`][caliper.Scene] with its `points`, `lines`, `arrows`, `boxes`, `mesh`, `image`,
    `depth`, `segmentation`, `camera`, `transform`, `classes` and `clear` methods
    ([Scene Calls](scene-calls.md)).

    Scenes travel over [`serve`][caliper.serve]: the notebook widget with `kind="scene"`, the
    browser page and a hub. With only the shared-memory session or the in-process window open, a
    scene call warns once and does nothing there. The scene module is imported on first use, so
    importing caliper stays light.

    A second call with the same `name` returns the same scene and updates `up`, `units`, `rate` and
    `view_camera`. `up`, `units` and `rate` are set from the arguments of that call, so an omitted
    one returns to its default. `view_camera=None` leaves the starting camera as it is, and
    `view_camera={}` returns it to the fit.

    Args:
        name (str): The scene id: 1 to 63 bytes, with no `##`.
        space (str): `"3d"` or `"2d"`. Positions are `(N, 3)` in a 3-D scene and `(N, 2)` in a 2-D
            one. A scene keeps its space.
        up (str | None): In 3-D, the axis a view keeps upright when it opens, from `"+x"` to
            `"-z"`. In 2-D, the direction of y on screen, `"-y"` or `"+y"`. `None` is `"+y"` in 3-D
            and `"-y"` in 2-D.
        units (str): A note of at most 15 bytes shown with the view. Nothing is converted.
        rate (float | None): The default rate limit of each batch, in snapshots per second. `None`
            is 60 per second, and 0 means every call ([Rate Limits](scene-calls.md#rate-limits)).
        data_view (dict | None): Not built yet.
        view_camera (dict | str | None): The camera a 3-D view opens on: a dict with any of `target`
            (3 numbers), `distance` (above 0), `azimuth` and `elevation` (degrees, from -89 to 89),
            or the entity path of a camera to look through. Keys left out are filled from the fit.

    Returns:
        Scene: The scene.

    Raises:
        ValueError: When `name`, `space`, `up` or `units` is invalid, `rate` is negative or not
            finite, `view_camera` has an unknown key, a number that is not finite, a distance not
            above 0, an elevation outside -89 to 89 or a path outside the entity path grammar, or
            `view_camera` is given in a 2-D scene, or `space` differs from the space of the
            existing scene.
        TypeError: When `rate` is not a number, or `view_camera` is neither a dict nor a string,
            or one of its values has the wrong type.
        NotImplementedError: When `data_view` is given.
    """
    from . import _scene
    return _scene.scene(name, space=space, up=up, units=units, rate=rate, data_view=data_view,
                        view_camera=view_camera)


# ---------------------------------------------------------------------------
# audio (wire protocol 3.2, draft; caliper._audio)
# ---------------------------------------------------------------------------
__all__ += ["audio"]


def audio(name: str, samples, sample_rate: int, *, rate: float | None = None) -> bool:
    """Publish floating-point PCM audio clip `samples` to live audio view `name`.

    Audio publication stays off by default until ``CALIPER_AUDIO=1`` is set in the environment.
    When disabled, this call validates argument metadata without GPU synchronization or host copies
    and returns ``False``.

    Args:
        name (str): View id, 1 to 63 UTF-8 bytes with no ``##``.
        samples (numpy.ndarray | torch.Tensor): 1-D ``[frames]`` mono or 2-D ``[frames, channels]``
            floating-point audio with 1 or 2 channels.
        sample_rate (int): Sample rate in Hz, from 8,000 to 192,000.
        rate (float | None): Optional publication rate limit in Hz.

    Returns:
        bool: ``True`` when an active network route accepted the clip, else ``False``.

    Raises:
        TypeError: When ``sample_rate`` is not an ``int`` or ``samples`` is not floating-point.
        ValueError: When ``name``, ``sample_rate``, ``rate``, shape, payload size, or finiteness
            breaks the audio contract.
    """
    from . import _audio
    return _audio.audio(name, samples, sample_rate, rate=rate)

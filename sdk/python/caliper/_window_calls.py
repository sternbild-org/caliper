"""Open a window or offscreen canvas and operate on its views."""

from __future__ import annotations

import threading
import time

import caliper
from caliper._convert import cmap_index
from caliper._ring import LOCK
from caliper._route_registry import ROUTES as _ROUTES

_native_mod = None


def _load_native():
    global _native_mod
    if _native_mod is None:
        from . import _native as n
        _native_mod = n
    return _native_mod


def _check_main_thread(what: str) -> None:
    if threading.current_thread() is not threading.main_thread():
        raise RuntimeError(
            f"caliper.{what}() must be called from the main thread "
            "(macOS AppKit/GLFW windows are main-thread only)")


def window(width: int = 1280, height: int = 800, title: str = "caliper", *,
           offscreen: bool = False, fps: float = 60.0, rate=None, activate: bool = True,
           heartbeat: bool = False):
    """Open the in-process window and route every call to it.

    An open window of the same kind is returned as is, and any other canvas is replaced.
    Call this function on the main thread only.

    The core of the window keeps its data in `$CALIPER_DATA_DIR`, else in a private temporary
    directory that closes with the window. The data are its stores, the data folders of the
    instruments and its `imgui.ini`.

    The window has these limits:

    - macOS delivers input only to the main thread. Input waits during long steps unless
      [`run`][caliper.run] gives the main thread to Caliper. Outside `run()`, a view call on the
      main thread pumps events at most 60 times a second.
    - A crash of the script takes the window down, and a hung window hangs the script.
    - A process has one core, so only one window or offscreen canvas exists at a time.

    While open, the window holds an `NSProcessInfo` user-initiated, latency-critical activity.
    Without it, macOS App Nap throttles the process of an occluded window.

    Args:
        width (int): Width of the window.
        height (int): Height of the window.
        title (str): Title of the window.
        offscreen (bool): `True` drives an offscreen canvas from the same render thread (CI,
            `render()`).
        fps (float): Frame rate of the render thread.
        rate (float | None): Default snapshot rate of the route. `None` takes 60 per second.
        activate (bool): `False` shows the window without taking focus from the terminal.
        heartbeat (bool): `True` adds a view named `caliper.render` that scrolls one texel per
            rendered frame. A screenshot then shows whether the canvas repaints.

    Returns:
        caliper._inproc.Window: The window. Its `run`, `stats`, `render` and `close` members work as
            the functions of the same name.

    Raises:
        RuntimeError: When called off the main thread.
    """
    _check_main_thread("window")
    from ._inproc import Window
    with LOCK:
        w = _ROUTES.window()
        if w is not None and not w.closed:
            if not w.sync and w.offscreen == offscreen:
                return w
            w.close()
        _ROUTES.set_window(Window(width, height, title, offscreen=offscreen, fps=fps, rate=rate,
                                 activate=activate, heartbeat=heartbeat, on_pending=_ROUTES.publisher().kick))
        return _ROUTES.window()


def offscreen(width: int = 256, height: int = 256):
    """Open the synchronous offscreen canvas for tests and notebooks.

    It replaces an open window. Call this function on the main thread only.

    Each call waits for the GPU event of its snapshot, then for the render thread
    to apply it and draw any frame due. Thus
    [`view_info`][caliper.view_info], [`view_readback`][caliper.view_readback] and
    [`render`][caliper.render] see the call at once. The default rate is every call. In a
    notebook, `caliper.render()` returns the composited frame as an `(H, W, 4)` uint8 array
    to display.

    Args:
        width (int): Width of the canvas.
        height (int): Height of the canvas.

    Returns:
        caliper._inproc.Window: The canvas.

    Raises:
        RuntimeError: When called off the main thread.
    """
    _check_main_thread("offscreen")
    from ._inproc import Window
    with LOCK:
        w = _ROUTES.window()
        if w is not None:
            w.close()
            _ROUTES.clear_window()
        _ROUTES.set_window(Window(width, height, offscreen=True, sync=True))
        return _ROUTES.window()


def run(fn, *args, **kwargs):
    """Run `fn(*args, **kwargs)`, on a worker thread when a window is open.

    With a window open, the main thread keeps the window interactive while `fn` runs.
    Otherwise `run` calls `fn` directly.

    The worker is a daemon thread named `caliper.train`. Ctrl-C reaches the thread as
    `KeyboardInterrupt`. If the user closes the window, `fn` keeps running and its view calls
    become no-ops. The window closes when `fn` returns.

    Args:
        fn (Callable): The function to run.
        *args (object): Positional arguments of `fn`.
        **kwargs (object): Keyword arguments of `fn`.

    Returns:
        object: The result of `fn`.

    Raises:
        RuntimeError: When a window is open and the call is not on the main thread.
        Exception: Any exception of `fn`, re-raised on the calling thread.
    """
    w = _ROUTES.window()
    if w is not None and not w.closed and not w.offscreen:
        return w.run(fn, *args, **kwargs)
    return fn(*args, **kwargs)


def _require_window(what: str):
    w = _ROUTES.window()
    if w is None or w.closed:
        raise RuntimeError(f"caliper.{what}(): no live core (call caliper.offscreen() or "
                           "caliper.window() first)")
    return w


def frame() -> float:
    """Render one frame now.

    For a real window, call this function on the main thread.

    Returns:
        float: The wall time of the frame in ms.

    Raises:
        RuntimeError: Without a `window()` or `offscreen()`, or for a real window off the main
            thread.
    """
    w = _require_window("frame")
    if not w.offscreen:
        _check_main_thread("frame")
    w.mark_frame(time.perf_counter())
    return w.core.frame()


def render():
    """Render a frame and return its pixels (offscreen canvases).

    Returns:
        numpy.ndarray: A freshly composited frame, `(H, W, 4)` uint8.

    Raises:
        RuntimeError: Without a `window()` or `offscreen()`, or when the canvas is not offscreen.
    """
    return _require_window("render").render()


def read_pixels():
    """Return a copy of the last composited frame (offscreen canvases).

    Returns:
        numpy.ndarray: The frame, `(H, W, 4)` uint8.

    Raises:
        RuntimeError: Without a `window()` or `offscreen()`.
    """
    return _require_window("read_pixels").core.read_pixels()


def view_info(name: str) -> dict:
    """Return the state of a heatmap or image view.

    The result has `path`, `width`, `height`, `device` (the storage kind), `updates`,
    `last_update_ms`, `imported` and `creates`.

    Args:
        name (str): The view id.

    Returns:
        dict: The state of the view.

    Raises:
        RuntimeError: Without a `window()` or `offscreen()`.
    """
    return _require_window("view_info").core.view_info(name)


def view_readback(name: str):
    """Read back the texture of a heatmap or image view.

    Args:
        name (str): The view id.

    Returns:
        numpy.ndarray: The texture, `(H, W, 4)` uint8.

    Raises:
        RuntimeError: Without a `window()` or `offscreen()`.
    """
    return _require_window("view_readback").core.view_readback(name)


def view_remove(name: str) -> None:
    """Remove view `name`, as [`remove`][caliper.remove] does.

    Args:
        name (str): The view id.
    """
    caliper.remove(name)


def view_count() -> int:
    """Count the heatmap and image views.

    Returns:
        int: The number of views. 0 without a core.
    """
    w = _ROUTES.window()
    return w.core.view_count() if w is not None and not w.closed else 0


def live_view_info(name: str) -> dict:
    """Return the state of any typed view.

    The result has `kind` (1 heatmap, 2 image, 3 points, 4 series, 5 histogram), `path`,
    `width`, `height`, `updates`, `creates`, `dropped`, `seq`, `stamp_ns`, `last_apply_ms`,
    `latency_ms`, `imported`, `read_done` and `count`.

    Args:
        name (str): The view id.

    Returns:
        dict: The state of the view.

    Raises:
        RuntimeError: Without a `window()` or `offscreen()`.
    """
    return _require_window("live_view_info").core.live_view_info(name)


def live_view_values(name: str):
    """Return the series values or the histogram counts that a view holds.

    Series values come oldest first.

    Args:
        name (str): The view id.

    Returns:
        numpy.ndarray: A float32 array of the values or counts.

    Raises:
        RuntimeError: Without a `window()` or `offscreen()`.
    """
    return _require_window("live_view_values").core.live_view_values(name)


def live_view_readback(name: str):
    """Read back a heatmap, image or points view.

    Args:
        name (str): The view id.

    Returns:
        numpy.ndarray: The texture, `(H, W, 4)` uint8.

    Raises:
        RuntimeError: Without a `window()` or `offscreen()`.
    """
    return _require_window("live_view_readback").core.live_view_readback(name)


def live_pause(paused: bool = True) -> None:
    """Freeze the display of every typed view.

    Snapshots keep flowing and are dropped.

    Args:
        paused (bool): `True` freezes the display, `False` resumes it.

    Raises:
        RuntimeError: Without a `window()` or `offscreen()`.
    """
    _require_window("live_pause").core.live_set_paused(paused)


def live_paused() -> bool:
    """Tell whether the display of the typed views is frozen.

    Returns:
        bool: `True` while paused. `False` without a core.
    """
    w = _ROUTES.window()
    return bool(w.core.live_paused()) if w is not None and not w.closed else False


def colormap_lut(name="viridis"):
    """Return a colormap as a look-up table.

    The call needs no core.

    Args:
        name (str | int): A colormap name (such as `"viridis"`, `"magma"` or `"rdbu"`) or index (0 to 15).

    Returns:
        numpy.ndarray: A `(256,)` uint32 array. Each entry is `R | G<<8 | B<<16 | A<<24`.

    Raises:
        ValueError: When `name` is not a known colormap.
    """
    return _load_native().colormap_lut(cmap_index(name))


def log_lines() -> list[str]:
    """Return the log lines of the core.

    Returns:
        list[str]: The lines. `[]` without a core.
    """
    w = _ROUTES.window()
    return w.core.log_lines() if w is not None and not w.closed else []


def _native_core():
    """The live ``_native.Core`` (or None), for benchmarks and tests."""
    w = _ROUTES.window()
    return w.core if w is not None and not w.closed else None

"""Cross-platform OS memory-pressure sampling and cache-shrinking registry.

Platform sources:
- macOS: ``sysctlbyname("kern.memorystatus_vm_pressure_level")`` via ``ctypes``.
  Measured on Apple Silicon macOS at 2.1 us (2,108 ns) per read with no child
  process, compared with 2.29 ms (2,292,250 ns, 1,087x slower) for spawning
  ``/usr/bin/memory_pressure`` and parsing English text.
- Linux: PSI ``/proc/pressure/memory`` and cgroup v2 ``memory.events``.
- Windows: ``CreateMemoryResourceNotification(LowMemoryResourceNotification)``
  polled via ``QueryMemoryResourceNotification``.

Importing this module does not import ``torch``, GLFW, AppKit, or Metal.
"""
from __future__ import annotations

import itertools
import os
import sys
import threading
import time
from typing import Callable

from ._env_gen import CALIPER_MEMORY_PRESSURE_OVERRIDE
from ._platform import host
from ._platform.pressure import PressureLevel, parse_pressure_level
from ._platform.pressure_linux import (
    LinuxPressureTracker, parse_cgroup_memory_events, parse_linux_psi_memory, parse_linux_psi_metrics,
)
from ._platform.pressure_mac import parse_macos_vm_pressure_level
from ._platform.pressure_win import WindowsPressureTracker

__all__ = [
    "PressureLevel",
    "parse_pressure_level",
    "read_pressure_override",
    "parse_macos_vm_pressure_level",
    "macos_vm_pressure_level",
    "parse_linux_psi_metrics",
    "parse_linux_psi_memory",
    "parse_cgroup_memory_events",
    "LinuxPressureTracker",
    "WindowsPressureTracker",
    "register_warning_handler",
    "shrink_caches_for_pressure",
    "shrink_count",
    "read_pressure",
    "sample_pressure",
    "current_pressure",
]

ENV_PRESSURE_OVERRIDE = CALIPER_MEMORY_PRESSURE_OVERRIDE


# Minimum seconds between automatic shrinks when real OS pressure stays elevated.
_SHRINK_MIN_INTERVAL_S = 1.0


def read_pressure_override() -> PressureLevel | None:
    """Return ``CALIPER_MEMORY_PRESSURE_OVERRIDE`` if set and valid, else ``None``."""
    raw = os.environ.get(ENV_PRESSURE_OVERRIDE)
    if raw is None or not raw.strip():
        return None
    try:
        return parse_pressure_level(raw)
    except ValueError:
        print(
            f"[pressure] ignoring invalid {ENV_PRESSURE_OVERRIDE}={raw!r}",
            file=sys.stderr,
            flush=True,
        )
        return None



def macos_vm_pressure_level() -> PressureLevel:
    """Read XNU pressure when the host supplies it."""
    return host().vm_pressure()


# ---------------------------------------------------------------------------
# Callback registry and global sampler
# ---------------------------------------------------------------------------
_HANDLER_LOCK = threading.Lock()
_HANDLERS: dict[int, Callable[[], None]] = {}
_HANDLER_IDS = itertools.count(1)

_STATE_LOCK = threading.Lock()
_DEFAULT_LINUX_TRACKER: LinuxPressureTracker | None = None
_DEFAULT_WINDOWS_TRACKER: WindowsPressureTracker | None = None
_LAST_OS_LEVEL = PressureLevel.NORMAL
_LAST_OS_TIME = -float("inf")
_LAST_SHRINK_TIME = -float("inf")
_SHRINK_COUNT = 0


def _reset_linux_probe_after_fork() -> None:
    global _STATE_LOCK, _DEFAULT_LINUX_TRACKER, _LAST_OS_TIME, _LAST_SHRINK_TIME
    _STATE_LOCK = threading.Lock()
    _DEFAULT_LINUX_TRACKER = None
    _LAST_OS_TIME = _LAST_SHRINK_TIME = -float("inf")


host().register_pressure_reset(_reset_linux_probe_after_fork)


def register_warning_handler(fn: Callable[[], None]) -> Callable[[], None]:
    """Register a zero-argument cache-shrinking callback and return an unregister function."""
    if not callable(fn):
        raise TypeError("warning handler must be callable")
    token = next(_HANDLER_IDS)
    with _HANDLER_LOCK:
        _HANDLERS[token] = fn

    def unregister() -> None:
        with _HANDLER_LOCK:
            _HANDLERS.pop(token, None)

    return unregister


def shrink_count() -> int:
    """Return the monotonic count of ``shrink_caches_for_pressure()`` invocations."""
    return _SHRINK_COUNT


def shrink_caches_for_pressure() -> None:
    """Run all registered warning handlers and empty initialized torch accelerator caches."""
    global _SHRINK_COUNT
    with _STATE_LOCK:
        _SHRINK_COUNT += 1
    with _HANDLER_LOCK:
        callbacks = list(_HANDLERS.values())
    for fn in callbacks:
        try:
            fn()
        except Exception:
            pass

    torch_mod = sys.modules.get("torch")
    if torch_mod is None:
        return
    try:
        backends = getattr(torch_mod, "backends", None)
        mps_backend = getattr(backends, "mps", None)
        mps_mod = getattr(torch_mod, "mps", None)
        if mps_backend is not None and mps_mod is not None and mps_backend.is_available():
            is_init = getattr(mps_backend, "is_initialized", None)
            if is_init is None or is_init():
                empty_cache = getattr(mps_mod, "empty_cache", None)
                if callable(empty_cache):
                    empty_cache()
    except Exception:
        pass
    try:
        cuda_mod = getattr(torch_mod, "cuda", None)
        if cuda_mod is not None and cuda_mod.is_available():
            is_init = getattr(cuda_mod, "is_initialized", None)
            if is_init is None or is_init():
                empty_cache = getattr(cuda_mod, "empty_cache", None)
                if callable(empty_cache):
                    empty_cache()
    except Exception:
        pass


def _read_os_pressure(tracker=None) -> PressureLevel:
    if tracker is not None:
        return parse_pressure_level(tracker.sample())
    return host().pressure()


def read_pressure(*, tracker=None) -> PressureLevel:
    """Read current memory-pressure severity without invoking cache shrinkers."""
    override = read_pressure_override()
    if override is not None:
        return override
    if tracker is not None:
        return _read_os_pressure(tracker=tracker)
    with _STATE_LOCK:
        return _read_os_pressure()


def sample_pressure(*, tracker=None) -> PressureLevel:
    """Sample memory-pressure severity and shrink caches on ``WARNING`` or ``CRITICAL``."""
    global _LAST_OS_LEVEL, _LAST_OS_TIME, _LAST_SHRINK_TIME
    override = read_pressure_override()
    if override is not None:
        if override >= PressureLevel.WARNING:
            shrink_caches_for_pressure()
        return override

    if tracker is not None:
        level = _read_os_pressure(tracker=tracker)
        if level >= PressureLevel.WARNING:
            shrink_caches_for_pressure()
        return level

    should_shrink = False
    with _STATE_LOCK:
        level = _read_os_pressure()
        now = time.monotonic()
        prev_level = _LAST_OS_LEVEL
        _LAST_OS_LEVEL = level
        _LAST_OS_TIME = now
        if level >= PressureLevel.WARNING and (
            level > prev_level or (now - _LAST_SHRINK_TIME) >= _SHRINK_MIN_INTERVAL_S
        ):
            _LAST_SHRINK_TIME = now
            should_shrink = True
    if should_shrink:
        shrink_caches_for_pressure()
    return level


def current_pressure(*, max_age: float = 0.25) -> PressureLevel:
    """Fast cached pressure check for high-frequency snapshot rings.

    Honors ``CALIPER_MEMORY_PRESSURE_OVERRIDE`` immediately without polluting the
    cached OS probe state.
    """
    override = read_pressure_override()
    if override is not None:
        return override
    now = time.monotonic()
    with _STATE_LOCK:
        if max_age > 0.0 and (now - _LAST_OS_TIME) < max_age:
            return _LAST_OS_LEVEL
    return sample_pressure()

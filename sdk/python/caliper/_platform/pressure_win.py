"""Windows low memory notifications."""
from __future__ import annotations
import ctypes
import threading
from typing import Callable

from .pressure import PressureLevel

# ---------------------------------------------------------------------------
# Windows: CreateMemoryResourceNotification / QueryMemoryResourceNotification
# ---------------------------------------------------------------------------
class WindowsPressureTracker:
    """Stateful Windows low-memory notification tracker.

    Maps ``False`` to ``NORMAL``, the first ``True`` to ``WARNING``, consecutive
    ``True`` readings after the warning shrink to ``CRITICAL``, and a subsequent
    ``False`` back to ``NORMAL``.
    """

    def __init__(self, *, query_fn: Callable[[], bool] | None = None):
        self._query_fn = query_fn
        self._handle: int | None = None
        self._was_low = False

    def _ensure_handle(self) -> int | None:
        if self._handle is not None:
            return self._handle
        windll = getattr(ctypes, "windll", None)
        if windll is None:
            return None
        try:
            k32 = windll.kernel32
            k32.CreateMemoryResourceNotification.argtypes = [ctypes.c_int]
            k32.CreateMemoryResourceNotification.restype = ctypes.c_void_p
            handle = k32.CreateMemoryResourceNotification(0)  # LowMemoryResourceNotification
            if handle:
                self._handle = int(handle)
        except (OSError, AttributeError):
            self._handle = None
        return self._handle

    def _query_os_low_memory(self) -> bool:
        handle = self._ensure_handle()
        if not handle:
            return False
        windll = getattr(ctypes, "windll", None)
        if windll is None:
            return False
        try:
            k32 = windll.kernel32
            k32.QueryMemoryResourceNotification.argtypes = [
                ctypes.c_void_p,
                ctypes.POINTER(ctypes.c_int),
            ]
            k32.QueryMemoryResourceNotification.restype = ctypes.c_int
            state = ctypes.c_int(0)
            if k32.QueryMemoryResourceNotification(ctypes.c_void_p(handle), ctypes.byref(state)):
                return bool(state.value)
        except (OSError, AttributeError):
            pass
        return False

    def sample(self) -> PressureLevel:
        low = bool(self._query_fn()) if self._query_fn is not None else self._query_os_low_memory()
        if not low:
            self._was_low = False
            return PressureLevel.NORMAL
        if not self._was_low:
            self._was_low = True
            return PressureLevel.WARNING
        return PressureLevel.CRITICAL

    def close(self) -> None:
        handle, self._handle = self._handle, None
        if handle:
            windll = getattr(ctypes, "windll", None)
            if windll is not None:
                try:
                    windll.kernel32.CloseHandle(ctypes.c_void_p(handle))
                except (OSError, AttributeError):
                    pass

    def __del__(self) -> None:
        self.close()

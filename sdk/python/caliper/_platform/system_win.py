"""Windows process and application services."""
import ctypes
import os

from .system_other import (
    vm_pressure,
    autorelease_functions, batch_pool_scope, default_device, device, metal_memory,
    physical_footprint, register_pressure_reset, rss_unit,
)


def app_folder(home, env, fallback):
    # The agent and the sender have distinct defaults when APPDATA is absent.
    return os.path.join(env.get("APPDATA") or fallback(), "Caliper")


def private_folder(folder, *, fd=None):
    # The POSIX mode and ownership checks do not describe a Windows ACL.
    return ""


def parent_pid():
    # The run watcher relies on POSIX reparenting.
    return None


def ram_capacity(cgroup_max_text) -> int | None:
    windll = getattr(ctypes, "windll", None)
    if windll is None:
        return None

    class _MemoryStatusEx(ctypes.Structure):
        _fields_ = [
            ("dwLength", ctypes.c_uint32),
            ("dwMemoryLoad", ctypes.c_uint32),
            ("ullTotalPhys", ctypes.c_uint64),
            ("ullAvailPhys", ctypes.c_uint64),
            ("ullTotalPageFile", ctypes.c_uint64),
            ("ullAvailPageFile", ctypes.c_uint64),
            ("ullTotalVirtual", ctypes.c_uint64),
            ("ullAvailVirtual", ctypes.c_uint64),
            ("ullAvailExtendedVirtual", ctypes.c_uint64),
        ]

    status = _MemoryStatusEx()
    status.dwLength = ctypes.sizeof(_MemoryStatusEx)
    try:
        if windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status)):
            return int(status.ullTotalPhys)
    except (OSError, AttributeError):
        pass
    return None


def pressure():
    from .. import _memory_pressure as samples
    if samples._DEFAULT_WINDOWS_TRACKER is None:
        samples._DEFAULT_WINDOWS_TRACKER = samples.WindowsPressureTracker()
    return samples._DEFAULT_WINDOWS_TRACKER.sample()

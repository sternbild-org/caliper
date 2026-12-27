"""Windows process and application services."""
import ctypes
import os

from .system_other import (
    autorelease_functions,
    batch_pool_scope,
    physical_footprint,
    probe_device,
    rss_unit,
)


def socket_error_text(error: OSError) -> str:
    return f"socket error {error.winerror or error.errno}"


def peak_resident_bytes() -> int:
    import psutil
    info = psutil.Process().memory_info()
    return int(getattr(info, "peak_wset", info.rss))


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

"""Mac memory, application support and process services."""
import ctypes
from contextlib import contextmanager
from functools import lru_cache
import os
import sys

from . import device_host as device
from .system_posix import parent_pid, private_folder

default_device = "mps"
rss_unit = 1  # Darwin reports ru_maxrss in bytes.


def app_folder(home, env, fallback):
    return os.path.join(home, "Library", "Application Support", "Caliper")


@lru_cache(maxsize=1)
def _darwin_sysctlbyname():
    lib = ctypes.CDLL("/usr/lib/libSystem.B.dylib")
    fn = ctypes.CFUNCTYPE(
        ctypes.c_int,
        ctypes.c_char_p,
        ctypes.c_void_p,
        ctypes.POINTER(ctypes.c_size_t),
        ctypes.c_void_p,
        ctypes.c_size_t,
    )(("sysctlbyname", lib))
    return fn


def ram_capacity(cgroup_max_text) -> int | None:
    try:
        sysctlbyname = _darwin_sysctlbyname()
        mem = ctypes.c_uint64(0)
        size = ctypes.c_size_t(ctypes.sizeof(mem))
        if sysctlbyname(b"hw.memsize", ctypes.byref(mem), ctypes.byref(size), None, 0) == 0:
            return int(mem.value)
    except (OSError, AttributeError):
        pass
    return None


def metal_memory() -> tuple[int, int]:
    """Query Metal default device working-set and max-buffer sizes without importing torch."""
    try:
        metal = ctypes.CDLL("/System/Library/Frameworks/Metal.framework/Metal")
        objc = ctypes.CDLL("/usr/lib/libobjc.A.dylib")

        create_dev = ctypes.CFUNCTYPE(ctypes.c_void_p)(("MTLCreateSystemDefaultDevice", metal))
        sel_reg = ctypes.CFUNCTYPE(ctypes.c_void_p, ctypes.c_char_p)(("sel_registerName", objc))
        msg_u64 = ctypes.CFUNCTYPE(ctypes.c_uint64, ctypes.c_void_p, ctypes.c_void_p)(("objc_msgSend", objc))
        msg_void = ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.c_void_p)(("objc_msgSend", objc))

        dev = create_dev()
        if not dev:
            return 0, 0
        try:
            ws = int(msg_u64(dev, sel_reg(b"recommendedMaxWorkingSetSize")))
            max_buf = int(msg_u64(dev, sel_reg(b"maxBufferLength")))
            return ws, max_buf
        finally:
            msg_void(dev, sel_reg(b"release"))
    except (OSError, AttributeError):
        return 0, 0


@lru_cache(maxsize=1)
def autorelease_functions():
    import ctypes
    library = ctypes.CDLL("/usr/lib/libobjc.A.dylib")
    push, pop = library.objc_autoreleasePoolPush, library.objc_autoreleasePoolPop
    push.argtypes, push.restype = [], ctypes.c_void_p
    pop.argtypes, pop.restype = [ctypes.c_void_p], None
    return push, pop


@contextmanager
def batch_pool_scope():
    """Drain per-batch Objective-C Metal allocations during multi-batch attribution."""
    import torch
    if sys.getprofile() is not None:
        yield
        return
    push, pop = autorelease_functions()
    pools: dict[int, object] = {}
    tracked = {
        "compute_batch",
        "compute_partial_influences",
        "cache_activations",
        "calculate_delta_hook",
        "_get_decoder_vectors",
    }

    def _profiler(frame, event, _arg):
        if event not in ("call", "return"):
            return
        fn = frame.f_code.co_name
        if fn not in tracked or "circuit_tracer/" not in frame.f_code.co_filename:
            return
        key = id(frame)
        if event == "call":
            pools[key] = push()
        elif key in pools:
            pop(pools.pop(key))
            if fn == "compute_batch" and torch.backends.mps.is_available():
                torch.mps.synchronize()

    sys.setprofile(_profiler)
    try:
        yield
    finally:
        sys.setprofile(None)
        for pool in reversed(list(pools.values())):
            pop(pool)


def physical_footprint():
    """Read the macOS physical footprint, which includes unified device memory."""
    import ctypes

    class Usage(ctypes.Structure):
        _fields_ = [("uuid", ctypes.c_uint8 * 16)] + [
            (name, ctypes.c_uint64) for name in (
                "user", "system", "idle", "interrupt", "pageins", "wired",
                "resident", "physical", "start", "exit",
            )]

    usage = Usage()
    try:
        library = ctypes.CDLL("/usr/lib/libproc.dylib")
        library.proc_pid_rusage.argtypes = [ctypes.c_int, ctypes.c_int, ctypes.c_void_p]
        library.proc_pid_rusage.restype = ctypes.c_int
        if library.proc_pid_rusage(os.getpid(), 0, ctypes.byref(usage)) == 0:
            return int(usage.physical)
    except (OSError, AttributeError):
        pass
    return None


def pressure():
    from .pressure_mac import PressureLevel, parse_macos_vm_pressure_level
    try:
        sysctlbyname = _darwin_sysctlbyname()
        value = ctypes.c_int(0)
        size = ctypes.c_size_t(ctypes.sizeof(value))
        rc = sysctlbyname(
            b"kern.memorystatus_vm_pressure_level",
            ctypes.byref(value),
            ctypes.byref(size),
            None,
            0,
        )
        if rc == 0:
            return parse_macos_vm_pressure_level(int(value.value))
    except (OSError, AttributeError):
        pass
    return PressureLevel.NORMAL


def register_pressure_reset(reset):
    pass


vm_pressure = pressure

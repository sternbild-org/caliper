"""Objective-C autorelease pools for tensor operations on Metal buffers."""
from contextlib import contextmanager
import ctypes
from functools import cache
import sys

from . import _device


@cache
def autorelease_functions():
    # The Objective-C runtime supplies one pair of functions for the process.
    library = ctypes.CDLL("/usr/lib/libobjc.A.dylib")
    push, pop = library.objc_autoreleasePoolPush, library.objc_autoreleasePoolPop
    push.argtypes, push.restype = [], ctypes.c_void_p
    pop.argtypes, pop.restype = [ctypes.c_void_p], None
    return push, pop


@contextmanager
def autorelease_scope(device):
    """Release temporary Objective-C objects after one unit of work."""
    # Only a device with Metal buffers creates these objects, and the
    # Objective-C runtime is available only on macOS.
    if not _device.working_set(device):
        yield
        return
    if sys.platform != "darwin":
        raise ValueError("Device autorelease scopes require macOS")
    push, pop = autorelease_functions()
    pool = push()
    try:
        yield
    finally:
        pop(pool)

"""Objective-C autorelease pools for tensor operations on MPS."""
from contextlib import contextmanager
import ctypes
from functools import cache
import sys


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
    """Accept a ``torch.device`` and release temporary objects after MPS work."""
    # Tensor devices already identify the backend. Only MPS creates Metal
    # objects, and the Objective-C runtime is available only on macOS.
    if device.type != "mps":
        yield
        return
    if sys.platform != "darwin":
        raise ValueError("MPS autorelease scopes require macOS")
    push, pop = autorelease_functions()
    pool = push()
    try:
        yield
    finally:
        pop(pool)

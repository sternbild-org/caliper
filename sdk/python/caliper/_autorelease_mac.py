"""Objective-C autorelease pools for tensor operations on Metal buffers."""
from contextlib import contextmanager

from . import _device
from ._platform import host


@contextmanager
def autorelease_scope(device):
    """Release temporary Objective-C objects after one unit of work."""
    # Only a device with Metal buffers creates these objects, and the
    # Objective-C runtime is available only on macOS.
    if not _device.working_set(device):
        yield
        return
    push, pop = host().autorelease_functions()
    pool = push()
    try:
        yield
    finally:
        pop(pool)

"""Objective-C autorelease pools for tensor operations on MPS."""
from contextlib import contextmanager

from ._platform import host


@contextmanager
def autorelease_scope(device):
    """Release temporary Objective-C objects after one MPS work unit."""
    # Tensor devices already identify the backend. Only MPS creates Metal
    # objects, and the Objective-C runtime is available only on macOS.
    if device.type != "mps":
        yield
        return
    push, pop = host().autorelease_functions()
    pool = push()
    try:
        yield
    finally:
        pop(pool)

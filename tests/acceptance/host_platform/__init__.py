"""Native device requirements for the real-model suites."""
import sys

from . import device_cuda, device_mac

# The editor runs on Metal on Mac and CUDA on the desktop. The standalone
# viewer has a CUDA build on Linux and a Metal build on the other test hosts.
editor = device_mac if sys.platform == "darwin" else device_cuda
viewer = device_cuda if sys.platform == "linux" else device_mac
has_metal_app = sys.platform == "darwin"
has_cuda_producer = sys.platform == "linux"


def metal_preflight(python, env=None, *, budget=None, optional_torch=False):
    """The native Mac app also needs MPS in the interpreter that runs the example."""
    if has_metal_app:
        timeout = budget.timeout("PyTorch MPS preflight") if budget else None
        return device_mac.probe(python, env, timeout=timeout, optional_torch=optional_torch)
    return None

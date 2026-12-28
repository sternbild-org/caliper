"""Host contracts for tests that must also run before the first SDK import."""
import os
import sys

if sys.platform == "linux":
    from . import records_linux as records
else:
    from . import records_legacy as records

if os.name == "posix":
    from . import permissions_posix as permissions
else:
    from . import permissions_win as permissions

if sys.platform == "darwin":
    from .footprint_mac import footprint_mb
else:
    from .footprint_other import footprint_mb

# The native viewer and scene app fixtures use Metal. Shared CUDA slots require Linux.
has_viewer = sys.platform == "darwin"
has_cuda_slots = sys.platform == "linux"
# CMake builds the embed module caliper._native only on macOS.
has_embed_module = sys.platform == "darwin"
# The harness uses POSIX process groups, signals, waitpid, symlinks and shell scripts.
posix_processes = os.name == "posix"
# Chromium uses Metal on macOS and the software WebGPU adapter on Linux.
chromium_webgpu = "metal" if sys.platform == "darwin" else "swiftshader"


def shared_memory_names():
    """The names of the shared memory objects. macOS has no list of its objects."""
    return os.listdir("/dev/shm") if sys.platform == "linux" else []

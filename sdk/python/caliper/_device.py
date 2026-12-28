"""Device identity and native capabilities. A query never consumes a DLPack capsule."""
from __future__ import annotations

from dataclasses import dataclass
from functools import cache
import sys
import threading
from typing import NamedTuple

from ._devices_gen import DLPACK_DEVICE_KINDS, TORCH_NAMES, DeviceKind


class Capabilities(NamedTuple):
    # An absent adapter cannot promise any in-place operation.
    shared_segments: bool = False
    wraps_in_place: bool = False
    stream_ordered: bool = False
    object_buffer: bool = False
    registered_storage: bool = False


class RegistryUnavailable(NamedTuple):
    # Cache the diagnostic without retaining the import traceback.
    message: str


class Device(NamedTuple):
    kind: DeviceKind | None
    index: int

    @property
    def host(self):
        return self.kind == DeviceKind.CPU

    @property
    def capabilities(self) -> Capabilities:
        # Optional operations can copy to the host without a native registry.
        report = _capabilities(self.kind, self.index)
        return Capabilities() if isinstance(report, RegistryUnavailable) else report

    @property
    def import_capabilities(self) -> Capabilities | RegistryUnavailable:
        # A GPU program cannot import host storage, even without a registry.
        if self.host:
            return Capabilities()
        return _capabilities(self.kind, self.index)


def tensor(value) -> Device:
    """DLPack reports the type and ordinal independently of the framework."""
    try:
        code, index = value.__dlpack_device__()
    except (AttributeError, BufferError, TypeError, ValueError, RuntimeError, NotImplementedError):
        # Older torch releases expose storage and a device but cannot export every backend.
        return of(getattr(value, "device", None))
    return Device(DLPACK_DEVICE_KINDS.get(code), index)


def _registry():
    # A local-only install can have the live binding without the sender.
    try:
        from . import _netio
        return _netio
    except (ImportError, OSError) as error:
        netio_error = str(error)
    try:
        from . import _live
        return _live
    except (ImportError, OSError) as error:
        raise ImportError(
            f"Caliper Py cannot load the device registry from caliper._netio ({netio_error}) "
            f"or caliper._live ({error})."
        ) from error


@cache
def _capabilities(kind, index):
    # Adapter registration and the hardware features of an ordinal are fixed
    # for the process. Never enumerate devices in a per-snapshot path.
    if kind is None or index < 0:
        return Capabilities()
    try:
        return Capabilities(**_registry()._device_capabilities(int(kind), index))
    except (ImportError, OSError) as error:
        return RegistryUnavailable(str(error))
    except OverflowError:
        return Capabilities()


def memory(device):
    """The native probe supplies capacity, maximum buffer size and unified memory."""
    if device.kind is not None and device.index >= 0:
        try:
            return _registry()._device_memory(int(device.kind), device.index)
        except (ImportError, OSError, OverflowError):
            pass
    return 0, 0, False  # no capacity report


# PyTorch device adapter. Device arguments and allocation requests have no
# tensor yet. Resolve their framework names through the same generated kinds.
_NAMES = {name: kind for kind, name in TORCH_NAMES.items()}
HOST = TORCH_NAMES[DeviceKind.CPU]
BUFFER = TORCH_NAMES[DeviceKind.METAL]
STREAM = TORCH_NAMES[DeviceKind.CUDA]


def of(device) -> Device:
    if isinstance(device, str):
        name, sep, ordinal = device.partition(":")
        index = ordinal if sep else None
    else:
        name = getattr(device, "type", None)
        index = getattr(device, "index", None)
    kind = _NAMES.get(name)
    if kind is None:
        return Device(None, -1)
    if index is None:
        # Only indexed backends have a mutable current device. A bare request
        # must use the caller's current ordinal, even before the first tensor.
        if kind in (DeviceKind.CPU, DeviceKind.METAL):
            return Device(kind, 0)
        try:
            current = getattr(backend(device), "current_device", None)
            return Device(kind, int(current()) if current else 0)
        except (ImportError, AttributeError, AssertionError, RuntimeError):
            return Device(kind, -1)
    try:
        return Device(kind, int(index) if str(index).isascii() and str(index).isdigit() else -1)
    except ValueError:
        return Device(kind, -1)


def backend(device):
    import torch
    name = device.partition(":")[0] if isinstance(device, str) else device.type
    return getattr(torch, name)


def available(name):
    import torch
    probe = getattr(getattr(torch, "backends", None), name, None)
    if not hasattr(probe, "is_available"):
        probe = getattr(torch, name, None)
    return bool(probe and hasattr(probe, "is_available") and probe.is_available())


def preferred():
    # Torch builds normally expose one accelerator. Registry order resolves a tie.
    return next((name for name in _NAMES if name != HOST and available(name)), HOST)


def uses_buffer(device):
    return of(device).capabilities.object_buffer


def uses_stream(device):
    return of(device).capabilities.stream_ordered


def buffer_probe():
    import torch
    if available(BUFFER):
        # A live session must allocate buffers on the framework's own device.
        return torch.empty(1, device=BUFFER)
    return None


_CAPTURES = threading.local()


def permit_captures() -> None:
    """Let the device calls of this thread leave each graph capture of the script whole.

    A driver can end the capture at a call of another thread, also at a question for an event.
    Each thread of Caliper calls this before such a call. A script without a device pays nothing.
    """
    used = getattr(getattr(sys.modules.get("torch"), STREAM, None), "is_initialized", None)
    if getattr(_CAPTURES, "permitted", False) or used is None or not used():
        return
    _CAPTURES.permitted = True
    try:
        _registry()._device_permit_captures(int(_NAMES[STREAM]))
    except (ImportError, OSError):
        pass  # a script without the native modules keeps the mode of the thread


def queues_copies(device):
    """Whether an event of the framework can mark the end of a copy from the device."""
    requested = of(device)
    return not requested.host and (requested.capabilities.object_buffer or requested.capabilities.stream_ordered)


def mark(device):
    """Record an event behind the work that this thread queued on the device."""
    framework = backend(device)
    event = framework.Event()
    if uses_stream(device):
        event.record(framework.current_stream(device))
    else:
        event.record()
    return event


def slot(device):
    requested = of(device)
    if requested.host or requested.capabilities.object_buffer:
        return TORCH_NAMES[requested.kind], None
    if requested.capabilities.stream_ordered:
        return f"{TORCH_NAMES[requested.kind]}:{requested.index}", (int(requested.kind), requested.index)
    raise ValueError(f"unsupported live slot device {device!r}")


def stream_source(value):
    import torch
    if isinstance(value, torch.Tensor) and tensor(value).capabilities.stream_ordered:
        return value.device
    return None


def buffer_event():
    return backend(BUFFER).Event()


def supports_slots(device):
    caps = of(device).capabilities
    return caps.stream_ordered and caps.shared_segments


def kernel_compiler() -> tuple[str, int]:
    """Find the run-time compiler that the framework brought for its CUDA version.

    The result is the path of the library, empty when no package has it, and the major CUDA
    version of the framework, 0 without a framework.
    """
    from importlib import metadata

    torch = sys.modules.get("torch")
    major = int((torch and torch.version.cuda or "0").partition(".")[0])
    for package in ("nvidia-cuda-nvrtc", f"nvidia-cuda-nvrtc-cu{major}"):
        try:
            files = metadata.files(package) or ()
        except metadata.PackageNotFoundError:
            continue
        for file in files:
            if file.name == f"libnvrtc.so.{major}":
                return str(file.locate()), major
    return "", major


def array_protocol(value):
    return hasattr(value, "__cuda_array_interface__") or hasattr(value, "__dlpack__")


@dataclass(frozen=True)
class MachineInfo:
    """Public capacity fields retain their names for Python callers."""
    ram_bytes: int = 0
    metal_working_set_bytes: int = 0
    metal_max_buffer_bytes: int = 0
    cuda_total_bytes: int = 0
    cuda_shared_physical_memory: bool = False


def working_set(device):
    # A budget can be requested before the backend loads, or for a simulated device.
    return of(device).kind == DeviceKind.METAL


def indexed(device):
    return of(device).kind == DeviceKind.CUDA


def stream_memory(device):
    target = of(device)
    if target.kind != DeviceKind.CUDA or target.index < 0:
        return False, False
    try:
        from ._netio import _device_capabilities, _device_memory
        caps = _device_capabilities(int(target.kind), target.index)
        return caps.get("shared_segments", False), _device_memory(int(target.kind), target.index)[2]
    except (ImportError, OSError, OverflowError, TypeError):
        return False, False  # no native evidence of shared pages


def buffer_memory():
    # A process can request a budget before it imports the sender or torch.
    try:
        from ._live import _device_memory
        return _device_memory(int(DeviceKind.METAL), 0)[:2]
    except (ImportError, OSError):
        return 0, 0


def capacity(device):
    if device is None:
        if "torch" not in sys.modules:
            return buffer_memory()[0]
        device = preferred()
    target = of(device)
    if target.host or target.kind is None:
        return 0
    try:
        if working_set(device):
            if "torch" in sys.modules and available(BUFFER):
                return int(backend(device).recommended_max_memory())
            return buffer_memory()[0]
        if available(TORCH_NAMES[target.kind]):
            return int(backend(device).get_device_properties(device).total_memory)
    except (AttributeError, AssertionError, ImportError, RuntimeError):
        pass  # use the driver report when the framework lacks a capacity query
    return memory(target)[0]


def enable_transformer_backend():
    import os
    # TransformerLens requires an explicit opt-in before it imports its backend.
    os.environ.setdefault("TRANSFORMERLENS_ALLOW_MPS", "1")


def fixture_display():
    import os
    from ._env_gen import CALIPER_FIXTURE_DISPLAY_MPS
    # The fixture stays on the host unless a display test requests the extra allocation.
    return os.environ.get(CALIPER_FIXTURE_DISPLAY_MPS, "0") == "1"


def allocation_label(device):
    return TORCH_NAMES[of(device).kind].upper()

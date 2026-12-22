"""Services for a host without native accelerator or pressure probes."""

from . import device_host as device
from .system_posix import app_folder, parent_pid, private_folder

default_device = None
rss_unit = 1024  # getrusage reports KiB on non-Darwin Unix systems.


def ram_capacity(cgroup_max_text):
    return None


def metal_memory():
    return 0, 0


def physical_footprint():
    return None


def autorelease_functions():
    raise ValueError("MPS autorelease scopes require macOS")


def batch_pool_scope():
    from contextlib import nullcontext
    return nullcontext()


def pressure():
    from .pressure import PressureLevel
    return PressureLevel.NORMAL


def register_pressure_reset(reset):
    pass


vm_pressure = pressure

"""Services for a host without a native accelerator."""

from .system_posix import app_folder, parent_pid, private_folder

rss_unit = 1024  # getrusage reports KiB on non-Darwin Unix systems.


def probe_device(device, active):
    return device


def ram_capacity(cgroup_max_text):
    return None


def physical_footprint():
    return None


def autorelease_functions():
    raise ValueError("Device autorelease scopes require macOS")


def batch_pool_scope():
    from contextlib import nullcontext
    return nullcontext()

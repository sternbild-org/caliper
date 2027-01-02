"""Linux RAM limits and stream devices."""
import os
from pathlib import Path

from .system_other import (
    autorelease_functions, batch_pool_scope,
    physical_footprint, rss_unit,
)
from .system_posix import app_folder, parent_pid, private_folder


# Linux inputs from machine_budget_detail in machine_budget.h. Limits are unsigned byte counts.
MEMBERSHIP = "/proc/self/cgroup"
UNIFIED = "0::"
GROUP_ROOT = "/sys/fs/cgroup"
GROUP_LIMIT = "memory.max"
GROUP_USAGE = "memory.current"
MEM_INFO = "/proc/meminfo"
AVAILABLE = "MemAvailable:"
MEMORY_UNIT = "kB"
UNIT_BYTES = 1024
_UINT64_MAX = (1 << 64) - 1


def probe_device(device, active):
    # Only a shared pool keeps the ordinal of its memory decision.
    if active and device.index is None:
        import torch
        from .. import _device

        ordinal = _device.of(device).index
        if ordinal >= 0:
            return torch.device(device.type, ordinal)
    return device


def parse_cgroup_memory_max(text: str) -> int | None:
    """Return a numeric cgroup v2 limit, including zero, or None for max or invalid input."""
    if not isinstance(text, str):
        return None
    stripped = text.strip(" \t\r\n")
    if not stripped.isascii() or not stripped.isdigit():
        return None
    try:
        value = int(stripped.lstrip("0") or "0")
        return value if value <= _UINT64_MAX else None
    except ValueError:
        return None


def _linux_cgroup_dirs() -> tuple[Path, ...]:
    root = Path(GROUP_ROOT)
    try:
        proc_cgroup = Path(MEMBERSHIP).read_text(encoding="utf-8")
    except OSError:
        proc_cgroup = ""
    for line in proc_cgroup.splitlines():
        if line.startswith(UNIFIED):
            rel = line.removeprefix(UNIFIED).lstrip("/")
            cur = root / rel if rel else root
            directories = []
            while cur != root:
                directories.append(cur)
                cur = cur.parent
            return (*directories, root)
    return (root,)


def _linux_cgroup_memory_max(cgroup_max_text: str | None = None) -> int | None:
    if cgroup_max_text is not None:
        return parse_cgroup_memory_max(cgroup_max_text)
    limits: list[int] = []
    for path in _linux_cgroup_dirs():
        try:
            parsed = parse_cgroup_memory_max((path / GROUP_LIMIT).read_text(encoding="utf-8"))
        except OSError:
            continue
        if parsed is not None:
            limits.append(parsed)
    return min(limits) if limits else None


def _parse_linux_mem_available(text: str) -> int | None:
    for line in text.splitlines():
        if not line.startswith(AVAILABLE):
            continue
        parts = line.split()
        if len(parts) == 3 and parts[0] == AVAILABLE and parts[2] == MEMORY_UNIT:
            amount = parse_cgroup_memory_max(parts[1])
            if amount is not None and amount <= _UINT64_MAX // UNIT_BYTES:
                return amount * UNIT_BYTES
        break
    return None


def _linux_available_memory_bytes() -> int | None:
    """Read room for additional allocations in the Linux shared pool."""
    try:
        available = _parse_linux_mem_available(
            Path(MEM_INFO).read_text(encoding="ascii", errors="replace")
        )
    except OSError:
        available = None

    for directory in _linux_cgroup_dirs():
        try:
            limit = parse_cgroup_memory_max((directory / GROUP_LIMIT).read_text(encoding="ascii"))
            if limit is None:
                continue
            if limit == 0:
                return 0
            current = parse_cgroup_memory_max((directory / GROUP_USAGE).read_text(encoding="ascii"))
            if current is not None:
                room = max(0, limit - current)
                available = room if available is None else min(available, room)
        except (OSError, ValueError):
            continue
    return available


def ram_capacity(cgroup_max_text: str | None = None) -> int | None:
    host_ram = 0
    try:
        pages = os.sysconf("SC_PHYS_PAGES")
        page_size = os.sysconf("SC_PAGE_SIZE")
        if pages > 0 and page_size > 0 and pages <= _UINT64_MAX // page_size:
            host_ram = int(pages) * int(page_size)
    except (AttributeError, OSError, ValueError):
        host_ram = 0
    cg_limit = _linux_cgroup_memory_max(cgroup_max_text=cgroup_max_text)
    if cg_limit is not None:
        return min(host_ram, cg_limit) if host_ram > 0 else cg_limit
    return host_ram or None

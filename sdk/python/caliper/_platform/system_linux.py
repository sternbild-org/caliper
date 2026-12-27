"""Linux RAM limits and stream devices."""
import os
from pathlib import Path

from .system_other import (
    autorelease_functions,
    batch_pool_scope,
    physical_footprint,
    rss_unit,
)
from .system_posix import app_folder, parent_pid, private_folder


def watch_script(pid: int, closed: int):
    """Report the parent PID when its descriptor becomes readable."""
    import select

    poll = select.poll()
    script = os.pidfd_open(pid)
    poll.register(script, select.POLLIN)
    poll.register(closed, select.POLLIN)

    def ready():
        return {pid if fd == script else fd for fd, _ in poll.poll()}

    def forget_close():
        poll.unregister(closed)

    return ready, forget_close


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
    stripped = text.strip()
    if not stripped.isascii() or not stripped.isdigit():
        return None
    try:
        return int(stripped)
    except ValueError:
        return None


def _linux_cgroup_dirs() -> tuple[Path, ...]:
    root = Path("/sys/fs/cgroup")
    try:
        proc_cgroup = Path("/proc/self/cgroup").read_text(encoding="utf-8")
    except OSError:
        proc_cgroup = ""
    for line in proc_cgroup.splitlines():
        parts = line.split(":", 2)
        if len(parts) == 3 and parts[0] == "0":
            rel = parts[2].strip().lstrip("/")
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
            parsed = parse_cgroup_memory_max((path / "memory.max").read_text(encoding="utf-8"))
        except OSError:
            continue
        if parsed is not None:
            limits.append(parsed)
    return min(limits) if limits else None


def _parse_linux_mem_available(text: str) -> int | None:
    for line in text.splitlines():
        name, _, rest = line.partition(":")
        if name != "MemAvailable":
            continue
        parts = rest.split()
        if len(parts) == 2 and parts[1] == "kB" and parts[0].isascii() and parts[0].isdigit():
            try:
                return int(parts[0]) * 1024
            except ValueError:
                break
        break
    return None


def _linux_available_memory_bytes() -> int | None:
    """Read room for additional allocations in the Linux shared pool."""
    try:
        available = _parse_linux_mem_available(
            Path("/proc/meminfo").read_text(encoding="ascii", errors="replace")
        )
    except OSError:
        available = None

    for directory in _linux_cgroup_dirs():
        try:
            limit = parse_cgroup_memory_max((directory / "memory.max").read_text(encoding="ascii"))
            if limit is None:
                continue
            if limit == 0:
                return 0
            current = (directory / "memory.current").read_text(encoding="ascii").strip()
            if current.isascii() and current.isdigit():
                room = max(0, limit - int(current))
                available = room if available is None else min(available, room)
        except (OSError, ValueError):
            continue
    return available


def ram_capacity(cgroup_max_text: str | None = None) -> int | None:
    host_ram = 0
    try:
        pages = os.sysconf("SC_PHYS_PAGES")
        page_size = os.sysconf("SC_PAGE_SIZE")
        if pages > 0 and page_size > 0:
            host_ram = int(pages) * int(page_size)
    except (AttributeError, OSError, ValueError):
        host_ram = 0
    cg_limit = _linux_cgroup_memory_max(cgroup_max_text=cgroup_max_text)
    if cg_limit is not None:
        return min(host_ram, cg_limit) if host_ram > 0 else cg_limit
    return host_ram or None

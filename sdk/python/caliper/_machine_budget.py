"""Machine-derived memory budgets and hardware memory probes.

Every memory budget derives from physical RAM or the active accelerator's
working-set size with a floor and no upper ceiling, so limits scale with the
host machine instead of encoding a fixed machine-size assumption.

Importing this module does not import ``torch``, GLFW, AppKit, or graphics drivers.
"""
from __future__ import annotations

from . import _device
from . import _limits_gen as _limits
from ._device import MachineInfo, stream_memory as _stream_memory

import ctypes
from dataclasses import dataclass
from decimal import Decimal, InvalidOperation
from functools import lru_cache
import os
from pathlib import Path
import re
import sys
from typing import Any

from ._env_gen import (
    CALIPER_CONTROL_QUEUE_BYTES,
    CALIPER_GPU_MEMORY_BYTES,
    CALIPER_HISTORY_BUDGET,
    CALIPER_HUB_QUEUE_BYTES,
    CALIPER_HUB_RETAINED_BYTES,
    CALIPER_INTERP_MEMORY_BUDGET,
    CALIPER_KEEP_BYTES,
    CALIPER_MACHINE_RAM_BYTES,
    CALIPER_PROGRAM_OUTPUT_BYTES,
    CALIPER_WS_QUEUE_BYTES,
)

__all__ = [
    "MachineInfo",
    "BudgetShareRule",
    "HISTORY_BUDGET_RULE",
    "WS_QUEUE_BUDGET_RULE",
    "HUB_QUEUE_BUDGET_RULE",
    "HUB_RETAINED_BUDGET_RULE",
    "CONTROL_QUEUE_BUDGET_RULE",
    "KEEP_BUDGET_RULE",
    "PROGRAM_OUTPUT_BUDGET_RULE",
    "parse_byte_size",
    "parse_cgroup_memory_max",
    "physical_ram_bytes",
    "gpu_memory_bytes",
    "detect_machine_info",
    "derive_ram_share",
    "resolve_ram_budget",
    "history_budget_bytes",
    "ws_queue_budget_bytes",
    "hub_queue_budget_bytes",
    "hub_retained_budget_bytes",
    "control_queue_bytes",
    "keep_bytes",
    "program_output_bytes",
    "interp_host_budget_bytes",
    "interp_memory_budget_bytes",
]

_BYTE_SIZE_RE = re.compile(r"^\+?(\d+(?:\.\d+)?|\.\d+)\s*([a-zA-Z]*)$")
_BYTE_UNITS: dict[str, int] = {
    "": 1,
    "b": 1,
    "kb": 10**3,
    "mb": 10**6,
    "gb": 10**9,
    "tb": 10**12,
    "kib": 1 << 10,
    "mib": 1 << 20,
    "gib": _limits.PY_INTERP_MEMORY_BUDGET_FLOOR_BYTES,
    "tib": 1 << 40,
}

# Complement of 20% OS and host headroom when no accelerator working-set query applies.
_HOST_HEADROOM_SHARE = _limits.PY_INTERP_MEMORY_BUDGET_SHARE
_FALLBACK_INTERP_FLOOR_BYTES = _limits.PY_INTERP_MEMORY_BUDGET_FLOOR_BYTES


class CleanStop(RuntimeError):
    """A resource limit or signal requests a checkpoint and exit."""


@dataclass(frozen=True)
class BudgetShareRule:
    """RAM-derived budget rule: ``max(floor_bytes, int(ram_bytes * share))`` with no ceiling."""

    share: float
    floor_bytes: int
    env_var: str
    source: str = ""


# Named RAM-share budget rules matching src/protocol/base/machine_budget.h.
# Each floor preserves the prior baseline on smaller machines while the share scales
# linearly with physical RAM with no upper ceiling.
HISTORY_BUDGET_RULE = BudgetShareRule(
    _limits.HISTORY_BUDGET_SHARE,
    _limits.HISTORY_BUDGET_FLOOR_BYTES,
    CALIPER_HISTORY_BUDGET,
    "2% of physical RAM (768 MiB floor) for retained series history",
)
WS_QUEUE_BUDGET_RULE = BudgetShareRule(
    _limits.WS_SEND_QUEUE_BUDGET_SHARE,
    _limits.WS_SEND_QUEUE_BUDGET_FLOOR_BYTES,
    CALIPER_WS_QUEUE_BYTES,
    "1% of physical RAM (512 MiB floor) for WebSocket outbound queue",
)
HUB_QUEUE_BUDGET_RULE = BudgetShareRule(
    _limits.HUB_CLIENT_QUEUE_BUDGET_SHARE,
    _limits.HUB_CLIENT_QUEUE_BUDGET_FLOOR_BYTES,
    CALIPER_HUB_QUEUE_BYTES,
    "0.5% of physical RAM (160 MiB floor) for hub peer send queue",
)
HUB_RETAINED_BUDGET_RULE = BudgetShareRule(
    _limits.HUB_RETAINED_BUDGET_SHARE,
    _limits.HUB_RETAINED_BUDGET_FLOOR_BYTES,
    CALIPER_HUB_RETAINED_BYTES,
    "2% of physical RAM (1 GiB floor) for hub retained snapshot and series cache",
)
CONTROL_QUEUE_BUDGET_RULE = BudgetShareRule(
    _limits.CONTROL_QUEUE_BUDGET_SHARE,
    _limits.CONTROL_QUEUE_BUDGET_FLOOR_BYTES,
    CALIPER_CONTROL_QUEUE_BYTES,
    "0.1% of physical RAM (16 MiB floor) for per-connection control frame queue",
)
KEEP_BUDGET_RULE = BudgetShareRule(
    _limits.PY_MANAGED_KEEP_BYTES_SHARE,
    _limits.PY_MANAGED_KEEP_BYTES_FLOOR_BYTES,
    CALIPER_KEEP_BYTES,
    "2% of physical RAM (1 GiB floor) for retained managed-run checkpoints",
)
PROGRAM_OUTPUT_BUDGET_RULE = BudgetShareRule(
    _limits.PY_PROGRAM_OUTPUT_BUDGET_SHARE,
    _limits.PY_PROGRAM_OUTPUT_BUDGET_FLOOR_BYTES,
    CALIPER_PROGRAM_OUTPUT_BYTES,
    "0.2% of physical RAM (64 MiB floor) for retained program output buffers",
)


def parse_byte_size(text: str) -> int:
    """Parse a positive byte size with an optional decimal or binary unit suffix.

    Accepted case-insensitive units: ``B``, ``KB`` (10^3), ``MB`` (10^6),
    ``GB`` (10^9), ``TB`` (10^12), ``KiB`` (2^10), ``MiB`` (2^20), ``GiB`` (2^30),
    and ``TiB`` (2^40). Raises ``ValueError`` for non-positive, boolean,
    non-finite, or malformed inputs.
    """
    if isinstance(text, bool) or not isinstance(text, str):
        raise ValueError(f"byte size must be a positive string, got {text!r}")
    stripped = text.strip()
    if not stripped:
        raise ValueError("byte size must not be empty")
    match = _BYTE_SIZE_RE.match(stripped)
    if match is None:
        raise ValueError(f"invalid byte size {text!r}")
    number_text, unit_text = match.group(1), match.group(2).lower()
    scale = _BYTE_UNITS.get(unit_text)
    if scale is None:
        raise ValueError(f"unknown byte unit {match.group(2)!r} in {text!r}")
    try:
        value = Decimal(number_text)
    except InvalidOperation as exc:
        raise ValueError(f"invalid numeric byte size {text!r}") from exc
    if not value.is_finite() or value <= 0:
        raise ValueError(f"byte size must be positive and finite, got {text!r}")
    result = int(value * scale)
    if result <= 0:
        raise ValueError(f"byte size rounds below 1 byte: {text!r}")
    return result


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


def _env_byte_size(env_var: str) -> int | None:
    raw = os.environ.get(env_var)
    if raw is None or not raw.strip():
        return None
    try:
        return parse_byte_size(raw)
    except ValueError as exc:
        print(f"[budget] ignoring invalid {env_var}={raw!r}: {exc}", file=sys.stderr, flush=True)
        return None


@lru_cache(maxsize=1)
def _darwin_sysctlbyname():
    lib = ctypes.CDLL("/usr/lib/libSystem.B.dylib")
    fn = ctypes.CFUNCTYPE(
        ctypes.c_int,
        ctypes.c_char_p,
        ctypes.c_void_p,
        ctypes.POINTER(ctypes.c_size_t),
        ctypes.c_void_p,
        ctypes.c_size_t,
    )(("sysctlbyname", lib))
    return fn


def _darwin_physical_ram_bytes() -> int:
    try:
        sysctlbyname = _darwin_sysctlbyname()
        mem = ctypes.c_uint64(0)
        size = ctypes.c_size_t(ctypes.sizeof(mem))
        if sysctlbyname(b"hw.memsize", ctypes.byref(mem), ctypes.byref(size), None, 0) == 0:
            return int(mem.value)
    except (OSError, AttributeError):
        pass
    return 0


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


def _linux_physical_ram_bytes(cgroup_max_text: str | None = None) -> int | None:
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


def _win32_physical_ram_bytes() -> int:
    windll = getattr(ctypes, "windll", None)
    if windll is None:
        return 0

    class _MemoryStatusEx(ctypes.Structure):
        _fields_ = [
            ("dwLength", ctypes.c_uint32),
            ("dwMemoryLoad", ctypes.c_uint32),
            ("ullTotalPhys", ctypes.c_uint64),
            ("ullAvailPhys", ctypes.c_uint64),
            ("ullTotalPageFile", ctypes.c_uint64),
            ("ullAvailPageFile", ctypes.c_uint64),
            ("ullTotalVirtual", ctypes.c_uint64),
            ("ullAvailVirtual", ctypes.c_uint64),
            ("ullAvailExtendedVirtual", ctypes.c_uint64),
        ]

    status = _MemoryStatusEx()
    status.dwLength = ctypes.sizeof(_MemoryStatusEx)
    try:
        if windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status)):
            return int(status.ullTotalPhys)
    except (OSError, AttributeError):
        pass
    return 0


def _psutil_physical_ram_bytes() -> int:
    try:
        import psutil
        return int(psutil.virtual_memory().total)
    except Exception:
        return 0


def _ram_capacity_bytes(*, platform: str | None = None, cgroup_max_text: str | None = None) -> int | None:
    """Keep a zero cgroup cap distinct from an unknown capacity until policy selection."""
    override = _env_byte_size(CALIPER_MACHINE_RAM_BYTES)
    if override is not None:
        return override

    plat = sys.platform if platform is None else platform
    total = 0
    if plat == "darwin":
        total = _darwin_physical_ram_bytes()
    elif plat.startswith("linux"):
        total = _linux_physical_ram_bytes(cgroup_max_text=cgroup_max_text)
        if total is not None:
            return total
    elif plat == "win32":
        total = _win32_physical_ram_bytes()

    return total or _psutil_physical_ram_bytes() or None


def physical_ram_bytes(*, platform: str | None = None, cgroup_max_text: str | None = None) -> int:
    """Return usable physical RAM in bytes, honoring ``CALIPER_MACHINE_RAM_BYTES``."""
    return _ram_capacity_bytes(platform=platform, cgroup_max_text=cgroup_max_text) or 0


def gpu_memory_bytes(device: Any = None) -> int:
    """Use the configured override or the device capacity reported by its adapter."""
    override = _env_byte_size(CALIPER_GPU_MEMORY_BYTES)
    return _device.capacity(device) if override is None else override


def detect_machine_info(
    *,
    device: Any = None,
    platform: str | None = None,
    cgroup_max_text: str | None = None,
) -> MachineInfo:
    """Keep the two capacity reports separate for callers that need buffer limits."""
    ram = physical_ram_bytes(platform=platform, cgroup_max_text=cgroup_max_text)
    working_set, max_buffer = _device.buffer_memory()
    total, shared = 0, False
    # A host capacity check must not initialize a framework.
    if _device.indexed(device) or (device is None and "torch" in sys.modules):
        target = _device.STREAM if device is None else device
        total = gpu_memory_bytes(target)
        _, shared = _stream_memory(target)
    return MachineInfo(ram, working_set, max_buffer, total, shared)


def derive_ram_share(rule: BudgetShareRule, ram_bytes: int) -> int:
    """Compute ``max(rule.floor_bytes, int(ram_bytes * rule.share))`` with no ceiling."""
    ram = max(0, int(ram_bytes))
    return max(rule.floor_bytes, int(ram * rule.share))


def resolve_ram_budget(rule: BudgetShareRule, *, ram_bytes: int | None = None) -> int:
    """Resolve ``rule`` from its environment override or physical RAM."""
    override = _env_byte_size(rule.env_var)
    if override is not None:
        return override
    total = physical_ram_bytes() if ram_bytes is None else ram_bytes
    return derive_ram_share(rule, total)


def history_budget_bytes(*, ram_bytes: int | None = None) -> int:
    """Retained series history budget (2% of RAM, 768 MiB floor, ``CALIPER_HISTORY_BUDGET``)."""
    return resolve_ram_budget(HISTORY_BUDGET_RULE, ram_bytes=ram_bytes)


def ws_queue_budget_bytes(*, ram_bytes: int | None = None) -> int:
    """WebSocket send queue budget (1% of RAM, 512 MiB floor, ``CALIPER_WS_QUEUE_BYTES``)."""
    return resolve_ram_budget(WS_QUEUE_BUDGET_RULE, ram_bytes=ram_bytes)


def hub_queue_budget_bytes(*, ram_bytes: int | None = None) -> int:
    """Hub peer send queue budget (0.5% of RAM, 160 MiB floor, ``CALIPER_HUB_QUEUE_BYTES``)."""
    return resolve_ram_budget(HUB_QUEUE_BUDGET_RULE, ram_bytes=ram_bytes)


def hub_retained_budget_bytes(*, ram_bytes: int | None = None) -> int:
    """Hub retained cache budget (2% of RAM, 1 GiB floor, ``CALIPER_HUB_RETAINED_BYTES``)."""
    return resolve_ram_budget(HUB_RETAINED_BUDGET_RULE, ram_bytes=ram_bytes)


def control_queue_bytes(*, ram_bytes: int | None = None) -> int:
    """Per-connection control queue budget (0.1% of RAM, 16 MiB floor, ``CALIPER_CONTROL_QUEUE_BYTES``)."""
    return resolve_ram_budget(CONTROL_QUEUE_BUDGET_RULE, ram_bytes=ram_bytes)


def keep_bytes(*, ram_bytes: int | None = None) -> int:
    """Retained managed-run checkpoints budget (2% of RAM, 1 GiB floor, ``CALIPER_KEEP_BYTES``)."""
    return resolve_ram_budget(KEEP_BUDGET_RULE, ram_bytes=ram_bytes)


def program_output_bytes(*, ram_bytes: int | None = None) -> int:
    """Retained program output budget (0.2% of RAM, 64 MiB floor, ``CALIPER_PROGRAM_OUTPUT_BYTES``)."""
    return resolve_ram_budget(PROGRAM_OUTPUT_BUDGET_RULE, ram_bytes=ram_bytes)


def interp_host_budget_bytes(ram_bytes: int | None = None) -> int:
    """Host RSS budget for interpretability runs (80% of RAM, or ``CALIPER_INTERP_MEMORY_BUDGET``)."""
    override = _env_byte_size(CALIPER_INTERP_MEMORY_BUDGET)
    if override is not None:
        return override
    total = _ram_capacity_bytes() if ram_bytes is None else int(ram_bytes)
    if total is None or total < 0:
        return _FALLBACK_INTERP_FLOOR_BYTES
    return int(_HOST_HEADROOM_SHARE * total)


def interp_memory_budget_bytes(
    device: Any = _device.HOST,
    *,
    ram_bytes: int | None = None,
    gpu_bytes: int | None = None,
    _shared_physical_memory: bool | None = None,
) -> int:
    """Default memory budget for interpretability runs on ``device``.

    The explicit override takes precedence. A shared allocation pool draws
    from the host budget. Otherwise use the working set or device capacity
    when available, with the host budget as fallback.
    """
    override = _env_byte_size(CALIPER_INTERP_MEMORY_BUDGET)
    if override is not None:
        return override

    if _device.indexed(device):
        shared = _shared_physical_memory
        if shared is None:
            _, shared = _stream_memory(device)
        if shared:
            # Host pages and framework allocations draw from the same physical RAM.
            return interp_host_budget_bytes(ram_bytes)
    if device is not None and not _device.of(device).host:
        gpu = gpu_memory_bytes(device) if gpu_bytes is None else int(gpu_bytes)
        if gpu > 0:
            return gpu
    return interp_host_budget_bytes(ram_bytes)

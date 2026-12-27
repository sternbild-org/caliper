"""Machine-derived memory budgets and hardware memory probes.

Every memory budget derives from physical RAM or the active accelerator's
working-set size with a floor and no upper ceiling, so limits scale with the
host machine instead of encoding a fixed machine-size assumption.

Importing this module does not import ``torch``, GLFW, AppKit, or graphics drivers.
"""
from __future__ import annotations

import os
import re
import sys
from dataclasses import dataclass
from decimal import Decimal, InvalidOperation
from typing import Any

from . import _device
from ._device import MachineInfo
from ._device import stream_memory as _stream_memory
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
from ._platform import host
from ._platform.system_linux import (
    _linux_available_memory_bytes,
    _linux_cgroup_memory_max,
    parse_cgroup_memory_max,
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
    "gib": 1 << 30,
    "tib": 1 << 40,
}

# Complement of 20% OS and host headroom when no accelerator working-set query applies.
_HOST_HEADROOM_SHARE = 0.80
_FALLBACK_INTERP_FLOOR_BYTES = 1 << 30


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
    0.02,
    768 << 20,
    CALIPER_HISTORY_BUDGET,
    "2% of physical RAM (768 MiB floor) for retained series history",
)
WS_QUEUE_BUDGET_RULE = BudgetShareRule(
    0.01,
    512 << 20,
    CALIPER_WS_QUEUE_BYTES,
    "1% of physical RAM (512 MiB floor) for WebSocket outbound queue",
)
HUB_QUEUE_BUDGET_RULE = BudgetShareRule(
    0.005,
    160 << 20,
    CALIPER_HUB_QUEUE_BYTES,
    "0.5% of physical RAM (160 MiB floor) for hub peer send queue",
)
HUB_RETAINED_BUDGET_RULE = BudgetShareRule(
    0.02,
    1 << 30,
    CALIPER_HUB_RETAINED_BYTES,
    "2% of physical RAM (1 GiB floor) for hub retained snapshot and series cache",
)
CONTROL_QUEUE_BUDGET_RULE = BudgetShareRule(
    0.001,
    16 << 20,
    CALIPER_CONTROL_QUEUE_BYTES,
    "0.1% of physical RAM (16 MiB floor) for per-connection control frame queue",
)
KEEP_BUDGET_RULE = BudgetShareRule(
    0.02,
    1 << 30,
    CALIPER_KEEP_BYTES,
    "2% of physical RAM (1 GiB floor) for retained managed-run checkpoints",
)
PROGRAM_OUTPUT_BUDGET_RULE = BudgetShareRule(
    0.002,
    64 << 20,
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


def _env_byte_size(env_var: str) -> int | None:
    raw = os.environ.get(env_var)
    if raw is None or not raw.strip():
        return None
    try:
        return parse_byte_size(raw)
    except ValueError as exc:
        print(f"[budget] ignoring invalid {env_var}={raw!r}: {exc}", file=sys.stderr, flush=True)
        return None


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

    total = host(platform).ram_capacity(cgroup_max_text)
    return total if total is not None else (_psutil_physical_ram_bytes() or None)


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

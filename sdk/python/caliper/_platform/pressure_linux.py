"""Memory pressure from Linux PSI and cgroup events."""
from __future__ import annotations
import math
import os
from pathlib import Path
import threading
import time
from typing import Callable

from .pressure import PressureLevel

# ---------------------------------------------------------------------------
# Linux: PSI /proc/pressure/memory and cgroup v2 memory.events
# ---------------------------------------------------------------------------
# systemd-oomd v255 uses PSI full avg10 > 60% for at least 30 monotonic seconds.
# https://www.freedesktop.org/software/systemd/man/255/oomd.conf.html
# https://github.com/systemd/systemd/blob/v255/src/oom/oomd-util.c#L66-L100
# https://github.com/systemd/systemd/blob/v255/src/oom/oomd-util.c#L549
# https://github.com/systemd/systemd/blob/v255/src/oom/oomd-util.c#L579
# Keep the start time across delayed observations above the limit.
_PSI_FULL_LIMIT = 60.0
_PSI_FULL_DURATION = 30.0
# The kernel computes avg10 as a moving average with a 10-second period.
_PSI_AVERAGE_WINDOW = 10.0
# Use the existing native Caliper poll interval for the in-process sampler.
_PSI_POLL_INTERVAL = 0.5


def _linux_counter(text: str) -> int | None:
    if not text.isascii() or not text.isdigit():
        return None
    try:
        value = int(text)
    except ValueError:
        return None
    return value if value < (1 << 64) else None


def _linux_psi_percent(text: str) -> float | None:
    whole, dot, fraction = text.partition(".")
    if len(text) >= 64 or not text.isascii() or not whole.isdigit() or (dot and not fraction.isdigit()):
        return None
    value = float(text)
    return value if value <= 100.0 else None


def parse_linux_psi_metrics(text: str | None) -> dict[str, dict[str, float | int]]:
    """Parse ``/proc/pressure/memory`` lines into ``{'some': {...}, 'full': {...}}``."""
    metrics: dict[str, dict[str, float | int]] = {}
    if not isinstance(text, str):
        return metrics
    for line in text.splitlines():
        parts = line.strip().split()
        if not parts or parts[0] not in ("some", "full"):
            continue
        entry: dict[str, float | int] = {}
        for token in parts[1:]:
            key, _, raw_val = token.partition("=")
            if key == "total":
                value = _linux_counter(raw_val)
            elif key in ("avg10", "avg60", "avg300"):
                value = _linux_psi_percent(raw_val)
            else:
                continue
            if value is not None:
                entry[key] = value
            else:
                entry.pop(key, None)
        metrics[parts[0]] = entry
    return metrics


def parse_linux_psi_memory(text: str) -> PressureLevel:
    """Get the ``some`` warning from a single Linux PSI sample."""
    metrics = parse_linux_psi_metrics(text)
    some_avg10 = metrics.get("some", {}).get("avg10", 0.0)
    if some_avg10 > 0.0:
        return PressureLevel.WARNING
    return PressureLevel.NORMAL


def parse_cgroup_memory_events(text: str | None) -> dict[str, int]:
    """Parse Linux cgroup v2 ``memory.events`` key-value counters."""
    events: dict[str, int] = {}
    if not isinstance(text, str):
        return events
    for line in text.splitlines():
        parts = line.strip().split()
        if len(parts) != 2:
            continue
        key, raw_val = parts
        count = _linux_counter(raw_val)
        if count is not None:
            events[key] = count
    return events


def _read_linux_psi_file() -> str | None:
    try:
        return Path("/proc/pressure/memory").read_text(encoding="ascii", errors="replace")
    except OSError:
        return None


def _read_linux_cgroup_events_file() -> tuple[str, str] | None:
    root = Path("/sys/fs/cgroup")
    candidates: list[Path] = []
    try:
        proc_cgroup = Path("/proc/self/cgroup").read_text(encoding="utf-8")
    except OSError:
        proc_cgroup = ""
    for line in proc_cgroup.splitlines():
        parts = line.split(":", 2)
        if len(parts) == 3 and parts[0] == "0":
            rel = parts[2].strip().lstrip("/")
            cur = root / rel if rel else root
            candidates.append(cur / "memory.events")
            break
    root_events = root / "memory.events"
    if root_events not in candidates:
        candidates.append(root_events)
    for path in candidates:
        try:
            return str(path), path.read_text(encoding="ascii", errors="replace")
        except OSError:
            continue
    return None


class LinuxPressureTracker:
    """Track sustained full PSI and separate cgroup v2 event increases."""

    def __init__(
        self,
        *,
        psi_reader: Callable[[], str | None] | None = None,
        events_reader: Callable[[], str | tuple[str, str] | None] | None = None,
        clock: Callable[[], float] = time.monotonic,
        _poll_live: bool = False,
    ):
        self._psi_reader = _read_linux_psi_file if psi_reader is None else psi_reader
        self._events_reader = (
            _read_linux_cgroup_events_file if events_reader is None else events_reader
        )
        self._clock = clock
        self._poll_live = _poll_live
        self._polling = False
        self._lock = threading.Lock()
        self._full_since: float | None = None
        self._last_full: float | None = None
        self._last_full_total: int | None = None
        self._prev_some_total: int | None = None
        self._prev_events: dict[str, int] = {}
        self._events_source = ""

    def _update_full(self, full: dict[str, float | int]) -> bool:
        now = self._clock()
        last = self._last_full
        if (
            full.get("avg10", 0.0) <= _PSI_FULL_LIMIT
            or not math.isfinite(now)
            or now < 0.0
            or (last is not None and now < last)
        ):
            self._full_since = self._last_full = None
            self._last_full_total = None
            return False
        total = full.get("total")
        total = total if isinstance(total, int) else None
        # As in the native probe, use cumulative stall time to check a gap
        # longer than the avg10 period, even if the poller missed a sample.
        if last is not None and now - last > _PSI_AVERAGE_WINDOW:
            previous = self._last_full_total
            sustained = (
                total is not None and previous is not None and total >= previous
                and (total - previous) / 1e6 > (now - last) * _PSI_FULL_LIMIT / 100.0
            )
            if not sustained:
                self._full_since = None
        if self._full_since is None:
            self._full_since = now
        self._last_full = now
        self._last_full_total = total
        return now - self._full_since >= _PSI_FULL_DURATION

    def _poll_full(self) -> None:
        # Keep PSI observations near each other when foreground checks are sparse.
        # A background read must leave cgroup event deltas for foreground readers.
        while True:
            time.sleep(_PSI_POLL_INTERVAL)
            with self._lock:
                if self._full_since is not None:
                    metrics = parse_linux_psi_metrics(self._psi_reader())
                    self._update_full(metrics.get("full", {}))
                if self._full_since is None:
                    self._polling = False
                    return

    def sample(
        self,
        psi_text: str | None = None,
        events_text: str | None = None,
    ) -> PressureLevel:
        with self._lock:
            metrics = parse_linux_psi_metrics(self._psi_reader() if psi_text is None else psi_text)
            critical_psi = self._update_full(metrics.get("full", {}))
            if self._poll_live and self._full_since is not None and not self._polling:
                worker = threading.Thread(target=self._poll_full, daemon=True)
                self._polling = True
                try:
                    worker.start()
                except RuntimeError:
                    self._polling = False

            some = metrics.get("some", {})
            total = some.get("total")
            some_grew = False
            if isinstance(total, int):
                some_grew = self._prev_some_total is not None and total > self._prev_some_total
                self._prev_some_total = total

            event_sample = self._events_reader() if events_text is None else events_text
            if isinstance(event_sample, tuple):
                source, event_sample = event_sample
                if source != self._events_source:
                    self._events_source = source
                    self._prev_events.clear()
            events = parse_cgroup_memory_events(event_sample)
            grew = {key for key, value in events.items()
                    if key in self._prev_events and value > self._prev_events[key]}
            self._prev_events.update(events)

            if critical_psi or grew.intersection(("oom", "oom_kill", "max")):
                return PressureLevel.CRITICAL
            if "high" in grew or some_grew or some.get("avg10", 0.0) > 0.0:
                return PressureLevel.WARNING
            return PressureLevel.NORMAL

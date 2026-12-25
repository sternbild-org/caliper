"""Launch-stage telemetry for M27 load logs and behavioral macOS PyTorch scan detection.

This module uses only Python standard-library imports at top level so that a
runner can import it before ``import torch`` with negligible overhead and
without pulling in heavy packages.
"""

from __future__ import annotations

import builtins
import contextlib
import importlib.util
import os
from pathlib import Path
import sys
import threading
import time

# The startup hook runs before the package loads. Keep its default label in
# the generated table because a relative import would start the package.
# BEGIN generated warmup device
_WARMUP_DEVICE = "mps"
# END generated warmup device

CALIPER_LOAD_LOG = "CALIPER_LOAD_LOG"
CALIPER_RUN_DIR = "CALIPER_RUN_DIR"
CALIPER_DATA_DIR = "CALIPER_DATA_DIR"


_HOOK_LOCK = threading.RLock()
_ACTIVE_HOOK: _TorchImportHookState | None = None
_PYTHON_READY_NS: int | None = None
_TORCH_IMPORT_RECORDED = False
_FIRST_STEP_NS: int | None = None


class _TorchImportHookState:
    def __init__(
        self,
        orig_import,
        log_path: str | os.PathLike[str] | None,
        stamp_path: str | os.PathLike[str] | None,
        platform_override: str | None,
    ) -> None:
        self.orig_import = orig_import
        self.wrapper = None
        self.log_path = log_path
        self.stamp_path = stamp_path
        self.platform_override = platform_override
        self.in_progress = False
        self.done = False


def _sanitize_field(value: object) -> str:
    return str(value).replace("\t", " ").replace("\n", " ").replace("\r", " ")


def _resolve_log_path(log_path: str | os.PathLike[str] | None = None) -> Path | None:
    if log_path is None:
        run_dir = os.environ.get(CALIPER_RUN_DIR)
        if run_dir:
            return Path(run_dir) / "launch.tsv"
    raw = os.fspath(log_path) if log_path is not None else os.environ.get(CALIPER_LOAD_LOG, "")
    if not raw:
        return None
    return Path(raw)


def record_stage(
    stage: str,
    item: str,
    start_ns: int,
    end_ns: int | None = None,
    step: int = -1,
    log_path: str | os.PathLike[str] | None = None,
) -> bool:
    """Append a launch row to the managed run and to an explicit diagnostic log."""
    target = _resolve_log_path(log_path)
    if target is None:
        return False

    now = time.monotonic_ns()
    start = int(start_ns) if start_ns and start_ns > 0 else now
    end = now if end_ns is None else int(end_ns)
    if end < start:
        end = start

    clean_stage = _sanitize_field(stage)
    clean_item = _sanitize_field(item)
    row = (
        f"{clean_stage}\t{clean_item}\t{start}\t{end}\t"
        f"{int(step)}\t{os.getpid()}\t{threading.get_ident()}\n"
    )
    payload = row.encode("utf-8")
    written = _append_stage(target, payload)
    diagnostic = os.environ.get(CALIPER_LOAD_LOG) if log_path is None else None
    if diagnostic and Path(diagnostic) != target:
        return _append_stage(Path(diagnostic), payload) or written
    return written


def _append_stage(target: Path, payload: bytes) -> bool:
    try:
        parent = target.parent
        if parent and not parent.exists():
            parent.mkdir(parents=True, exist_ok=True)
        open_flags = os.O_APPEND | os.O_CREAT | os.O_WRONLY | getattr(os, "O_BINARY", 0)
        fd = os.open(os.fspath(target), open_flags, 0o600)
        try:
            view = memoryview(payload)
            written = 0
            while written < len(view):
                n = os.write(fd, view[written:])
                if n <= 0:
                    return False
                written += n
        finally:
            os.close(fd)
        return True
    except OSError:
        return False


# The launcher loads this module by path before it imports caliper. A relative
# import here would execute package initialization inside the import probe.
def _verification_service():
    path = Path(__file__).with_name("_platform") / "launch_mac.py"
    spec = importlib.util.spec_from_file_location("_caliper_verification", path)
    service = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(service)
    return service


_verification = _verification_service()
resolve_torch_stamp_path = _verification.resolve_torch_stamp_path
probe_torch_binary_identity = _verification.probe_torch_binary_identity
check_torch_first_launch = _verification.check_torch_first_launch
is_torch_first_launch = check_torch_first_launch
mark_torch_verified = _verification.mark_torch_verified


def record_python_ready(
    spawn_ns: int | None = None,
    log_path: str | os.PathLike[str] | None = None,
) -> int:
    """Emit the ``launch.python`` ready stage once per process."""
    global _PYTHON_READY_NS
    with _HOOK_LOCK:
        if _PYTHON_READY_NS is not None:
            return _PYTHON_READY_NS
        now = time.monotonic_ns()
        start = int(spawn_ns) if (spawn_ns is not None and spawn_ns > 0 and spawn_ns <= now) else now
        if record_stage("launch.python", "ready", start, now, -1, log_path=log_path):
            _PYTHON_READY_NS = now
        return now


def _restore_import_hook_locked(state: _TorchImportHookState) -> None:
    global _ACTIVE_HOOK
    if builtins.__import__ is state.wrapper:
        builtins.__import__ = state.orig_import
    state.in_progress = False
    state.done = True
    if _ACTIVE_HOOK is state:
        _ACTIVE_HOOK = None


def uninstall_torch_import_hook() -> None:
    """Restore ``builtins.__import__`` if the torch launch hook is still installed."""
    with _HOOK_LOCK:
        if _ACTIVE_HOOK is not None:
            _restore_import_hook_locked(_ACTIVE_HOOK)


def install_torch_import_hook(
    log_path: str | os.PathLike[str] | None = None,
    stamp_path: str | os.PathLike[str] | None = None,
    platform_override: str | None = None,
) -> bool:
    """Wrap ``builtins.__import__`` once to time the first top-level ``import torch``.

    The hook is thread-safe, idempotent per process, and restores the original
    ``__import__`` immediately when ``import torch`` completes or raises.
    """
    global _ACTIVE_HOOK
    with _HOOK_LOCK:
        if _TORCH_IMPORT_RECORDED or sys.modules.get("torch") is not None:
            if _ACTIVE_HOOK is not None:
                _restore_import_hook_locked(_ACTIVE_HOOK)
            return False

        if _ACTIVE_HOOK is not None and not _ACTIVE_HOOK.done:
            return False

        orig_import = builtins.__import__
        state = _TorchImportHookState(
            orig_import=orig_import,
            log_path=log_path,
            stamp_path=stamp_path,
            platform_override=platform_override,
        )

        def _hooked_import(name, globals=None, locals=None, fromlist=(), level=0):
            global _TORCH_IMPORT_RECORDED
            is_torch_root = level == 0 and (name == "torch" or name.startswith("torch."))
            if not is_torch_root:
                return state.orig_import(name, globals, locals, fromlist, level)

            with _HOOK_LOCK:
                capture = not state.done and not state.in_progress
                if capture:
                    if _TORCH_IMPORT_RECORDED or sys.modules.get("torch") is not None:
                        _restore_import_hook_locked(state)
                        capture = False
                    else:
                        state.in_progress = True

            if not capture:
                return state.orig_import(name, globals, locals, fromlist, level)

            try:
                active_log = state.log_path
                active_stamp = state.stamp_path
                active_platform = state.platform_override
                if _resolve_log_path(active_log) is None:
                    return state.orig_import(name, globals, locals, fromlist, level)

                first = check_torch_first_launch(
                    platform_override=active_platform,
                    stamp_path=active_stamp,
                )
                item = f"first_launch={1 if first else 0}"
                t0 = time.monotonic_ns()
                record_stage("launch.torch_import.begin", item, t0, t0, -1, log_path=active_log)

                try:
                    module = state.orig_import(name, globals, locals, fromlist, level)
                except BaseException as exc:
                    t1 = time.monotonic_ns()
                    record_stage(
                        "launch.torch_import.failed",
                        exc.__class__.__name__,
                        t0,
                        t1,
                        -1,
                        log_path=active_log,
                    )
                    raise
                else:
                    t1 = time.monotonic_ns()
                    _verification.after_import(active_platform, active_stamp)
                    record_stage("launch.torch_import", item, t0, t1, -1, log_path=active_log)
                    with _HOOK_LOCK:
                        _TORCH_IMPORT_RECORDED = True
                    return module
            finally:
                with _HOOK_LOCK:
                    _restore_import_hook_locked(state)

        state.wrapper = _hooked_import
        _ACTIVE_HOOK = state
        builtins.__import__ = _hooked_import
        return True


class _DeviceWarmupHandle:
    """Linear warmup span with ``sys.excepthook`` fallback when ``with`` indentation is undesirable."""

    def __init__(self, device: str, log_path: str | os.PathLike[str] | None = None) -> None:
        self.device = device
        self.log_path = log_path
        self.t0 = time.monotonic_ns()
        self._closed = False
        self._orig_excepthook = sys.excepthook
        record_stage("launch.device_warmup.begin", device, self.t0, self.t0, -1, log_path=log_path)

        def _hook(exc_type, exc_value, exc_tb):
            self.fail(exc_value if exc_value is not None else exc_type)
            self._orig_excepthook(exc_type, exc_value, exc_tb)

        self._hook = _hook
        sys.excepthook = _hook

    def _restore_hook(self) -> None:
        if sys.excepthook is self._hook:
            sys.excepthook = self._orig_excepthook

    def finish(self) -> None:
        if self._closed:
            return
        self._closed = True
        self._restore_hook()
        t1 = time.monotonic_ns()
        record_stage("launch.device_warmup", self.device, self.t0, t1, -1, log_path=self.log_path)

    def fail(self, exc: object) -> None:
        if self._closed:
            return
        self._closed = True
        self._restore_hook()
        exc_name = exc.__name__ if isinstance(exc, type) else exc.__class__.__name__
        t1 = time.monotonic_ns()
        record_stage(
            "launch.device_warmup.failed",
            f"{self.device}:{exc_name}",
            self.t0,
            t1,
            -1,
            log_path=self.log_path,
        )


def begin_device_warmup(
    device: str = _WARMUP_DEVICE,
    log_path: str | os.PathLike[str] | None = None,
) -> _DeviceWarmupHandle:
    """Start a linear device warmup span closed by :func:`end_device_warmup`."""
    return _DeviceWarmupHandle(device=device, log_path=log_path)


def end_device_warmup(handle: _DeviceWarmupHandle | None) -> None:
    """Finish a linear device warmup span started by :func:`begin_device_warmup`."""
    if handle is not None:
        handle.finish()


@contextlib.contextmanager
def device_warmup(
    device: str = _WARMUP_DEVICE,
    log_path: str | os.PathLike[str] | None = None,
):
    """Context manager emitting ``launch.device_warmup.begin`` and ``launch.device_warmup``."""
    t0 = time.monotonic_ns()
    record_stage("launch.device_warmup.begin", device, t0, t0, -1, log_path=log_path)
    try:
        yield t0
    except BaseException as exc:
        t1 = time.monotonic_ns()
        record_stage(
            "launch.device_warmup.failed",
            f"{device}:{exc.__class__.__name__}",
            t0,
            t1,
            -1,
            log_path=log_path,
        )
        raise
    else:
        t1 = time.monotonic_ns()
        record_stage("launch.device_warmup", device, t0, t1, -1, log_path=log_path)


def record_gpu_programs_installed(
    count: int,
    start_ns: int,
    log_path: str | os.PathLike[str] | None = None,
) -> int:
    """Emit the ``launch.gpu_programs`` installed stage."""
    now = time.monotonic_ns()
    start = int(start_ns) if (start_ns and start_ns > 0 and start_ns <= now) else now
    clean_count = max(0, int(count))
    record_stage(
        "launch.gpu_programs",
        f"count={clean_count}",
        start,
        now,
        -1,
        log_path=log_path,
    )
    return now


def record_first_step(
    step: int = 1,
    start_ns: int | None = None,
    log_path: str | os.PathLike[str] | None = None,
) -> int:
    """Emit the ``launch.first_step`` stage once per process."""
    global _FIRST_STEP_NS
    with _HOOK_LOCK:
        if _FIRST_STEP_NS is not None:
            return _FIRST_STEP_NS
        now = time.monotonic_ns()
        start = int(start_ns) if (start_ns is not None and start_ns > 0 and start_ns <= now) else now
        step_int = int(step)
        if record_stage(
            "launch.first_step",
            f"step={step_int}",
            start,
            now,
            step_int,
            log_path=log_path,
        ):
            _FIRST_STEP_NS = now
        return now


class LaunchStageRecorder:
    """Stateful helper that binds one load-log path and verification stamp for a run."""

    def __init__(
        self,
        log_path: str | os.PathLike[str] | None = None,
        stamp_path: str | os.PathLike[str] | None = None,
        platform_override: str | None = None,
        spawn_ns: int | None = None,
    ) -> None:
        self.log_path = log_path
        self.stamp_path = stamp_path
        self.platform_override = platform_override
        self.spawn_ns = spawn_ns if (spawn_ns is not None and spawn_ns > 0) else time.monotonic_ns()
        self._first_step_recorded = False
        self._first_step_ns = 0

    def record_python_ready(self, spawn_ns: int | None = None) -> int:
        return record_python_ready(
            spawn_ns=self.spawn_ns if spawn_ns is None else spawn_ns,
            log_path=self.log_path,
        )

    def install_torch_import_hook(self) -> bool:
        return install_torch_import_hook(
            log_path=self.log_path,
            stamp_path=self.stamp_path,
            platform_override=self.platform_override,
        )

    def device_warmup(self, device: str = _WARMUP_DEVICE):
        return device_warmup(device=device, log_path=self.log_path)

    def record_gpu_programs_installed(self, count: int, start_ns: int) -> int:
        return record_gpu_programs_installed(
            count=count,
            start_ns=start_ns,
            log_path=self.log_path,
        )

    def record_first_step(self, step: int = 1, start_ns: int | None = None) -> int:
        if self._first_step_recorded:
            return self._first_step_ns
        self._first_step_ns = record_first_step(
            step=step,
            start_ns=start_ns,
            log_path=self.log_path,
        )
        self._first_step_recorded = True
        return self._first_step_ns

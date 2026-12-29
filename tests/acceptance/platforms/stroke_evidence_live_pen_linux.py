"""Run the stock Stroke Evidence proof with a hidden Linux window.

The trace reader waits for file changes and process exit on one thread.
The shared driver owns the app, the model and the evidence checks.
"""
from __future__ import annotations

import argparse
import ctypes
import io
import os
from pathlib import Path
import select
import struct
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.append(str(Path(__file__).resolve().parents[2] / "support"))
from platforms.desktop import NoGpu, check_stock_gpu, stock_runtime
from stroke_evidence_live_pen import ProofError, drive
from support_platform import exit_event

SUITE = "caliper_stroke_evidence_live_pen_linux_acceptance"


class LinuxEvents:
    """Watch the two open logs, the marker directory and the child process."""

    def __init__(self):
        self.poll = select.poll()
        self.libc = ctypes.CDLL(None, use_errno=True)
        self.files = self.libc.inotify_init1(os.O_CLOEXEC)
        if self.files < 0:
            raise OSError(ctypes.get_errno(), "inotify_init1")
        self.process = None

    def watch(self, files, pid):
        # linux/inotify.h defines IN_MODIFY for appends and IN_CREATE
        # and IN_MOVED_TO for new directory entries.
        changes = 0x00000002 | 0x00000100 | 0x00000080
        for fd in files:
            path = os.fsencode(f"/proc/self/fd/{fd}")
            if self.libc.inotify_add_watch(self.files, path, changes) < 0:
                raise OSError(ctypes.get_errno(), "inotify_add_watch")
        self.poll.register(self.files, select.POLLIN)
        self.process = exit_event(pid)
        if self.process is not None:
            self.poll.register(self.process, select.POLLIN)

    def wait(self):
        for fd, _ in self.poll.poll():
            if fd == self.files:
                # Trace.drain reads all complete rows and rechecks the marker.
                os.read(self.files, io.DEFAULT_BUFFER_SIZE)

    def close(self):
        os.close(self.files)
        if self.process is not None:
            os.close(self.process)


def linux_runtime(args, work, env):
    for name in ("DISPLAY", "WAYLAND_DISPLAY", "XDG_RUNTIME_DIR", "XDG_DATA_HOME", "XDG_CONFIG_HOME",
                 "XDG_CACHE_HOME", "XDG_STATE_HOME", "CUDA_CACHE_PATH", "CALIPER_TEST_UI_CLOCK", "PYTHONPATH"):
        if name in os.environ:
            env[name] = os.environ[name]
    return stock_runtime(args, work, env)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", required=True, type=Path)
    parser.add_argument("--mcp", required=True, type=Path)
    parser.add_argument("--work", required=True, type=Path)
    parser.add_argument("--capture-dir", required=True, type=Path)
    parser.add_argument("--data-dir", type=Path, default=Path(os.environ.get(
        "CALIPER_MNIST_DATA_DIR", Path.home() / ".cache/caliper/mnist")))
    parser.set_defaults(python=sys.executable, comparison=None)
    args = parser.parse_args()
    try:
        device = check_stock_gpu(args, ProofError)
        previous = os.umask(0o077)
        try:
            drive(args, device, runtime=linux_runtime, events=LinuxEvents)
        finally:
            os.umask(previous)
    except NoGpu as error:
        print(f"{SUITE} skipped: {error}")
        return 1 if os.environ.get("CALIPER_REQUIRE_GPU") == "1" else 77
    except ProofError as error:
        print(f"{SUITE} FAILED: {error}", file=sys.stderr)
        return 1
    except (ImportError, KeyError, ValueError, OSError, subprocess.SubprocessError, struct.error) as error:
        print(f"{SUITE} FAILED: {type(error).__name__} in the private runner or trace", file=sys.stderr)
        return 1
    print(f"{SUITE} passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

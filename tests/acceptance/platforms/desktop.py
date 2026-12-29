"""Check the model interpreter and the native renderer of a desktop run.

The driver owns the app and joins its log reader after shutdown. Only the
host fallback of the MNIST device resolver can skip a desktop GPU test.
"""
import importlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from threading import Condition, Thread

# Caliper App builds one native graphics backend per desktop platform.
_RENDERER = {"darwin": "metal", "linux": "vulkan"}
# Only the Linux producer accepts CUDA tensors.
has_cuda_producer = sys.platform == "linux"
MODEL_MODULES = ("torchvision", "caliper._netio")
PROGRAM_MODULES = (*MODEL_MODULES, "caliper._producer", "numpy")
SDK = str(Path(__file__).resolve().parents[3] / "sdk/python")


def x11_session():
    """The driver of the installed Linux package needs a desktop session of X11."""
    return sys.platform == "linux" and bool(os.environ.get("DISPLAY"))


class NoGpu(Exception):
    """The model interpreter has no supported GPU."""


def model_device():
    from caliper.examples.mnist import resolve_device

    device = resolve_device("auto")
    if device.type == "cpu":
        raise NoGpu("this machine has no GPU supported by a Caliper device adapter")
    return device


def slot_device():
    """The offscreen reader needs the selected adapter's explicit device index."""
    import torch
    from caliper.live import SessionTransport

    device = model_device()
    if not SessionTransport._supports_stream(device):
        raise AssertionError(f"{device} does not support shared slots")
    return torch.device(device.type, torch.accelerator.current_device_index())


def check_gpu(python, env, fail, modules=PROGRAM_MODULES):
    """Probe in the interpreter that runs the script, before the app starts."""
    result = subprocess.run([python, __file__, *modules], env=env, capture_output=True, text=True)
    if result.returncode == 77:
        raise NoGpu(result.stdout.strip())
    if result.returncode:
        raise fail(f"Model interpreter failed ({result.returncode}): {result.stderr.strip()}")
    device = result.stdout.strip()
    if not device.isidentifier():
        raise fail(f"Invalid model device report: {device!r}")
    print(f"Desktop GPU {device}", flush=True)
    return device


def check_renderer(log, fail):
    expected = _RENDERER[sys.platform]
    match = re.search(r"^\[renderer\] (\S+)", log, re.MULTILINE)
    if not match or match[1] != expected:
        raise fail(f"Expected {expected}, found {match[1] if match else 'no renderer report'}")


class ProcessLog:
    """Read the combined output of a process in order, keep it in a file and wait for its lines."""

    ui_stopped = None   # in the log of the app, the line of a UI script that stopped before its end

    def __init__(self, process, path):
        self.path = path
        self.lines = []
        self._ended = False
        self._news = Condition()
        self.reader = Thread(target=self._read, args=(process.stdout,))
        self.reader.start()

    def _public(self, line):
        """The text of the line for the file and for a failure, or None for a private line."""
        return line

    def _read(self, stream):
        try:
            with stream, self.path.open("w") as log:
                for line in stream:
                    with self._news:
                        if line := self._public(line):
                            log.write(line)
                            log.flush()
                            self.lines.append(line.rstrip("\n"))
                        self._news.notify_all()
        finally:
            with self._news:
                self._ended = True
                self._news.notify_all()

    def wake(self):
        """Let a wait read its fact again, after an event that this log does not show."""
        with self._news:
            self._news.notify_all()

    def wait_for(self, what, found, fail):
        """Wait until `found` gives a value. The stop of the UI script or the end of the output ends the wait."""
        # The probe of check_gpu runs this file without the folder of this module.
        from app_wait import NOTICE_S, short, wait

        def state():
            return f"last lines of {self.path.name} {short(self.lines[-5:])}"

        def reached():
            if value := found():
                return value
            if self.ui_stopped or self._ended:
                raise fail(f"{what}: {self.ui_stopped or 'the output ended'}; {state()}")
            return None

        with self._news:
            return wait(what, reached, lambda: self._news.wait(NOTICE_S), state)


class BrowserLog(ProcessLog):
    """The output of a browser helper: a line for each step and console message, and each result as JSON."""

    def __init__(self, process, path):
        self.process = process
        self.seen = {}        # the last step and the last lines, for the text of a wait
        self._results = 0
        super().__init__(process, path)

    def _public(self, line):
        from app_wait import redacted

        # An error of Node can hold the private link of the page.
        return redacted(line)

    def next_result(self, fail):
        """The next result, or None before it arrives. The end of the output raises `fail`."""
        ended = self._ended   # before the read of the lines, because the last line can be the result
        lines = list(self.lines)
        self.seen["last step"] = next((line for line in reversed(lines) if line.startswith("[step] ")), None)
        self.seen["last lines"] = lines[-5:]
        results = [line for line in lines if line.startswith("{")]
        if len(results) > self._results:
            self._results += 1
            return json.loads(results[self._results - 1])
        if ended:
            raise fail("the browser helper ended without a result")
        return None


class AppLog(ProcessLog):
    """The output of the app."""

    def __init__(self, app, work, name="app.log"):
        self.api_file = work / "data" / "api.json"
        self.api_line = None     # the announcement of the API, which can hold the session token
        super().__init__(app, work / name)

    def _public(self, line):
        # The announcement follows api.json and contains private connection details.
        if line.startswith("[api] Caliper API on "):
            self.api_line = line
            return None
        if line.startswith("[ui] stopped"):
            self.ui_stopped = line.strip()
        return line

    def wait_for_line(self, line, fail):
        self.wait_for(line, lambda: line in self.lines, fail)

    def wait_for_api(self, fail):
        self.wait_for("the API of the app", lambda: self.api_line or any(
            line.startswith("[api] not started:") for line in self.lines), fail)
        if not self.api_file.is_file():
            raise fail("Caliper App did not publish api.json. See app.log.")
        check_renderer(self.path.read_text(errors="replace"), fail)
        return self.api_file


def stock_model(args, env):
    """Set `env` for the interpreter that runs the stock model and return it.

    macOS gives None, because the app installs that interpreter in its first launch.
    """
    env.pop("CALIPER_RUN_PYTHON", None)
    source = env.pop("PYTHONPATH", None)
    if sys.platform != "linux":
        return None
    python = Path(args.app).resolve().parent.parent / "share/caliper/venv/bin/python"
    if not python.is_file():
        python = env["CALIPER_RUN_PYTHON"] = args.python
        env["PYTHONPATH"] = os.pathsep.join(filter(None, (SDK, source)))
    return python


def check_stock_gpu(args, fail):
    """Probe the interpreter of the stock model before the app starts."""
    env = os.environ.copy()
    if python := stock_model(args, env):
        return check_gpu(python, env, fail)
    # The test interpreter can report only the device. A wait reports a module that the app did not install.
    return check_gpu(args.python, dict(env, PYTHONPATH=SDK), fail, ())


def stock_runtime(args, work, env):
    """Use the installed runtime when present and the build interpreter in Linux CTest."""
    stock_model(args, env)
    if sys.platform == "linux":
        return Path(args.app).resolve(), Path(args.mcp).resolve(), []

    from .mac_setup import offline_setup, packaged_app
    if env.get("UV_OFFLINE", "").lower() in ("1", "true"):
        offline_setup(env, args.python)
    app, mcp = packaged_app(args, work)
    return app, mcp, [
        "setup until offered", "setup skip cli", "setup install python", "setup until done",
        "setup install feature examples", "setup until done",
    ]


if __name__ == "__main__":
    for module in sys.argv[1:]:
        importlib.import_module(module)
    try:
        print(model_device().type)
    except NoGpu as error:
        print(error)
        raise SystemExit(77)

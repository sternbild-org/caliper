"""Check the model interpreter and the native renderer of a desktop run.

The driver owns the app and joins its log reader after shutdown. Only the
host fallback of the MNIST device resolver can skip a desktop GPU test.
"""
import importlib
import os
from pathlib import Path
import re
import subprocess
import sys
from threading import Event, Thread

# Caliper App builds one native graphics backend per desktop platform.
_RENDERER = {"darwin": "metal", "linux": "vulkan"}
MODEL_MODULES = ("torchvision", "caliper._netio")
PROGRAM_MODULES = (*MODEL_MODULES, "caliper._producer", "numpy")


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


class AppLog:
    """Read the combined app stream in order until the API reports its result."""

    def __init__(self, app, work):
        self.path = work / "app.log"
        self.api_file = work / "data" / "api.json"
        self.started = Event()
        self.ui_stopped = None   # the line of a UI script that stopped before its end
        self.reader = Thread(target=self._read, args=(app.stdout,))
        self.reader.start()

    def _read(self, stream):
        try:
            with stream, self.path.open("w") as log:
                for line in stream:
                    # The announcement follows api.json and contains private connection details.
                    if line.startswith("[api] Caliper API on "):
                        self.started.set()
                        continue
                    log.write(line)
                    log.flush()
                    if line.startswith("[api] not started:"):
                        self.started.set()
                    if line.startswith("[ui] stopped"):
                        self.ui_stopped = line.strip()
        finally:
            self.started.set()

    def wait_for_api(self, fail):
        self.started.wait()
        if not self.api_file.is_file():
            raise fail("Caliper App did not publish api.json. See app.log.")
        check_renderer(self.path.read_text(errors="replace"), fail)
        return self.api_file


def stock_runtime(args, work, env):
    """Use the installed runtime when present and the build interpreter in Linux CTest."""
    if sys.platform == "linux":
        app = Path(args.app).resolve()
        runtime = app.parent.parent / "share/caliper/venv/bin/python"
        if runtime.is_file():
            env.pop("CALIPER_RUN_PYTHON", None)
            env.pop("PYTHONPATH", None)
        else:
            env["CALIPER_RUN_PYTHON"] = args.python
            sdk = str(Path(__file__).resolve().parents[3] / "sdk/python")
            env["PYTHONPATH"] = os.pathsep.join(filter(None, (sdk, env.get("PYTHONPATH"))))
        return app, Path(args.mcp).resolve(), []

    from .mac_setup import offline_setup, packaged_app
    env.pop("CALIPER_RUN_PYTHON", None)
    env.pop("PYTHONPATH", None)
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

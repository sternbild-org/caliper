"""Native GPU and renderer checks for the interpreter of a desktop run.

The driver owns the child process. A missing accelerator can skip an optional
lane. A wrong renderer or a broken installation always fails.
"""
import os
from pathlib import Path
import re
import subprocess
import sys

# The native desktop backends pair these framework and graphics devices.
_PAIR = {"darwin": ("mps", "metal"), "linux": ("cuda", "vulkan")}
_PROBE = """
import sys
try:
    import torch
except ModuleNotFoundError as error:
    if error.name == "torch":
        raise SystemExit(77)
    raise
if not torch.accelerator.is_available():
    raise SystemExit(77)
print(torch.accelerator.current_accelerator().type)
"""


def check_gpu(python, env, skip, fail):
    pair = _PAIR.get(sys.platform)
    if not pair:
        raise skip("No native desktop GPU on this platform")
    device, renderer = pair
    result = subprocess.run([python, "-c", _PROBE], env=env, capture_output=True, text=True)
    if result.returncode == 77:
        raise skip(f"PyTorch {device.upper()} is unavailable on this machine")
    if result.returncode:
        raise fail(f"PyTorch probe failed ({result.returncode}): {result.stderr.strip()}")
    actual = result.stdout.strip()
    if actual != device:
        raise fail(f"Expected PyTorch {device}, found {actual}")
    print(f"Desktop GPU {device}, expected renderer {renderer}", flush=True)
    return device


def check_renderer(log, fail):
    expected = _PAIR[sys.platform][1]
    match = re.search(r"^\[renderer\] (\S+)", log, re.MULTILINE)
    if not match or match[1].lower() != expected:
        raise fail(f"Expected {expected}, found {match[1] if match else 'no renderer report'}")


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

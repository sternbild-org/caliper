"""Native GPU and renderer checks for the interpreter of a desktop run.

The driver owns the child process. A missing accelerator can skip an optional
lane. A wrong renderer or a broken installation always fails.
"""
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

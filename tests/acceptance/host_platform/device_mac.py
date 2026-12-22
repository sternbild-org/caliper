"""MPS probe in the example interpreter."""
import subprocess

device = "mps"
label = "Metal/MPS"


def probe(python, env, *, timeout=None, optional_torch=False):
    # The stock suite distinguishes a missing optional dependency (CTest skip 77)
    # from a failed import. Exit 3 reports an installed Torch without this device.
    preamble = """try:
    import torch
except ModuleNotFoundError as exc:
    if exc.name == 'torch':
        raise SystemExit(77)
    raise
""" if optional_torch else "import torch\n"
    command = preamble + "raise SystemExit(0 if torch.backends.mps.is_available() else 3)"
    return subprocess.run([python, "-c", command], env=env, capture_output=True, text=True, timeout=timeout)

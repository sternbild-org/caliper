"""CUDA probe in the example interpreter."""
import subprocess

device = "cuda"
label = "CUDA"


def probe(python, env):
    # Exit 3 distinguishes an absent device from a failed import.
    command = "import torch; raise SystemExit(0 if torch.cuda.is_available() else 3)"
    return subprocess.run([python, "-c", command], env=env, capture_output=True, text=True)

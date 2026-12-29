"""Install the Linux archive for one MNIST driver and remove the installation on exit.

Only the driver output directory survives the run. The app, its Python
interpreter and all child processes use the private home of this installation.
"""

import argparse
import os
import shutil
import subprocess
import tarfile
import tempfile
from pathlib import Path


def run(archive: Path, driver: Path, output: Path, root: Path) -> int:
    cache = Path(os.environ.get("CALIPER_MNIST_DATA_DIR", Path.home() / ".cache/caliper/mnist"))
    # The model can write to its cache. Give it a private copy of the input files.
    shutil.copytree(cache.expanduser() / "MNIST/raw", root / "mnist/MNIST/raw")
    env = os.environ.copy()
    for name in ("PYTHONHOME", "PYTHONPATH", "CALIPER_RUN_PYTHON", "WAYLAND_DISPLAY", "DBUS_SESSION_BUS_ADDRESS"):
        env.pop(name, None)
    for name in ("HOME", "TMPDIR", "XDG_CACHE_HOME", "XDG_CONFIG_HOME", "XDG_DATA_HOME",
                 "XDG_STATE_HOME", "XDG_RUNTIME_DIR", "CALIPER_DATA_DIR"):
        folder = root / name
        folder.mkdir(mode=0o700)
        env[name] = str(folder)
    env["CALIPER_MNIST_DATA_DIR"] = str(root / "mnist")

    # The packager puts one release directory at the root of the archive.
    with tarfile.open(archive) as package:
        package.extractall(root / "release", filter="data")
    release, = (root / "release").iterdir()
    prefix = root / "prefix"
    subprocess.run(["sh", "install.sh", "--prefix", prefix, "--no-modify-path", "--demos", "mnist"],
                   cwd=release, env=env, check=True)
    python = prefix / "share/caliper/venv/bin/python"
    return subprocess.run([python, "-B", driver, "--app", prefix / "bin/caliper", "--work", root,
                           "--captures", output], cwd=root, env=env, check=False).returncode


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("driver", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as folder:
        return run(args.archive, args.driver.resolve(), args.output.resolve(), Path(folder))


if __name__ == "__main__":
    raise SystemExit(main())

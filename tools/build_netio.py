#!/usr/bin/env python3
"""Build caliper._netio, the native sender of caliper.serve(), on its own.

Use a C++17 compiler, CMake, Ninja (or make) and nanobind for this Python.
The wheel and the standalone build share the sender and its platform probe.
On Linux the probe also uses the device adapters. The script copies the module
into sdk/python/caliper/ and into the installed caliper package, if present.
Run it with the Python of the training script:

    .venv/bin/python tools/build_netio.py            # Release
    .venv/bin/python tools/build_netio.py --asan     # AddressSanitizer, plus the caliper_net tests

Run the script again after you reinstall the wheel.
On macOS the module is built for macOS 14 (Sonoma) or later, as
sdk/python/netio/CMakeLists.txt sets (cmake/CaliperMacOSTarget.cmake).
"""
from __future__ import annotations

import argparse
import glob
import importlib.util
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def installed_package() -> str | None:
    """The folder of the caliper package this Python imports when it is not the
    one in this tree (found without importing it), or None."""
    try:
        spec = importlib.util.find_spec("caliper")
    except (ImportError, ValueError):
        return None
    if spec is None or not spec.submodule_search_locations:
        return None
    d = os.path.realpath(list(spec.submodule_search_locations)[0])
    return None if d == os.path.realpath(os.path.join(ROOT, "sdk", "python", "caliper")) else d


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--asan", action="store_true", help="build with AddressSanitizer")
    ap.add_argument("--build-dir", default=None, help="default: build/netio (or build/netio-asan)")
    args = ap.parse_args()
    build = args.build_dir or os.path.join(ROOT, "build", "netio-asan" if args.asan else "netio")
    gen = ["-G", "Ninja"] if shutil.which("ninja") else []
    cfg = ["cmake", "-S", os.path.join(ROOT, "sdk", "python", "netio"), "-B", build, *gen,
           f"-DPython_EXECUTABLE={sys.executable}",
           f"-DCMAKE_BUILD_TYPE={'Debug' if args.asan else 'Release'}",
           f"-DNETIO_ASAN={'ON' if args.asan else 'OFF'}"]
    subprocess.run(cfg, check=True)
    subprocess.run(["cmake", "--build", build], check=True)
    built = glob.glob(os.path.join(build, "out", "_netio*"))
    if not built:
        print("the build produced no module", file=sys.stderr)
        return 1
    dests = [os.path.join(ROOT, "sdk", "python", "caliper")]
    other = installed_package()
    if other is not None:
        dests.append(other)
    for dest in dests:
        for old in glob.glob(os.path.join(dest, "_netio*")):
            os.remove(old)
        for f in built:
            shutil.copy2(f, dest)
            print(os.path.join(dest, os.path.basename(f)))
    return 0


if __name__ == "__main__":
    sys.exit(main())

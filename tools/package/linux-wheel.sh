#!/usr/bin/env bash
# Build the Linux arm64 wheel and test the installed package outside the checkout.
# Run from the repository root with submodules, Docker, CMake, Ninja and the pinned Emscripten.
set -euo pipefail

out=${1:?Pass the output directory for the tested wheel}
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
mkdir -p "$out" "$stage/wheels"

# Use the package minimum for both the CPython extension tag and the clean interpreter.
python_version=$(python3 -c 'import tomllib
with open("pyproject.toml", "rb") as project:
    print(tomllib.load(project)["project"]["requires-python"].removeprefix(">="))')
abi=cp${python_version/./}
# Docker starts processes outside the caller's CPU affinity. Keep the assigned CPUs.
cpus=$(awk '/^Cpus_allowed_list:/ {print $2}' /proc/self/status)

# The views and the native modules use the same dependency archives.
export CALIPER_SOURCE_CACHE_DIR=${CALIPER_SOURCE_CACHE_DIR:-$stage/sources}
mkdir -p "$CALIPER_SOURCE_CACHE_DIR"
python3 tools/package/build_wasm.py --out sdk/python/caliper/_web

# Build against the glibc baseline of the arm64 PyTorch wheels. The image supplies
# uv and auditwheel. Rust builds the locked WGSL crate inside the same environment.
docker run --rm -i --cpuset-cpus "$cpus" --user "$(id -u):$(id -g)" -e HOME=/tmp \
    -v "$PWD:/src:ro" -w /src -v "$stage/wheels:/wheel" \
    -v "$CALIPER_SOURCE_CACHE_DIR:/sources" -e CALIPER_SOURCE_CACHE_DIR=/sources \
    -e CI=true -e "PYTHON=/opt/python/$abi-$abi/bin/python" \
    quay.io/pypa/manylinux_2_28_aarch64 bash -euo pipefail <<'BUILD'
curl -fsSL https://sh.rustup.rs | sh -s -- -y --profile minimal --no-modify-path
export PATH="$HOME/.cargo/bin:$PATH"
# The package has no window. GLFW needs neither desktop backend at configure time.
uv build --wheel --python "$PYTHON" --out-dir /tmp/dist \
    --config-setting=build-dir=/tmp/build \
    --config-setting=cmake.define.GLFW_BUILD_WAYLAND=OFF \
    --config-setting=cmake.define.GLFW_BUILD_X11=OFF
auditwheel repair --plat "$AUDITWHEEL_PLAT" --wheel-dir /wheel /tmp/dist/caliper-*.whl
auditwheel show /wheel/caliper-*.whl
BUILD

# Check the same native modules and WebAssembly files as the Linux desktop package.
python3 -c 'from pathlib import Path
import sys
from tools.package.package_linux import wheel_web_assets
wheel, = sys.argv[1:]
wheel_web_assets(Path(wheel))' "$stage"/wheels/caliper-*.whl
modules=$(python3 -c 'from tools.package.package_linux import linux_wheel_modules
print(*sorted(linux_wheel_modules()))')

# Only the wheel crosses into the slim image. Require binary dependencies
# because this install must work without a compiler or source tree.
docker run --rm -i --cpuset-cpus "$cpus" -v "$stage/wheels:/wheel:ro" \
    -e CALIPER_TEST_RUN=1 -e CALIPER_DATA_DIR=/tmp/caliper -e "WHEEL_MODULES=$modules" \
    "python:$python_version-slim" sh -eu <<'TEST'
set -- /wheel/*.whl
python -I -m pip install --only-binary=:all: "$1"
python -I -c 'import importlib, os
modules = [importlib.import_module(f"caliper.{name}") for name in os.environ["WHEEL_MODULES"].split()]
print(*(module.__file__ for module in modules), sep="\n")'
# The hosted runner has no GPU. Resolve the examples extra from the CPU index
# after the imports prove that the native modules load without PyTorch.
python -I -m pip install --only-binary=:all: --index-url https://download.pytorch.org/whl/cpu "$1[examples]"
python -I -m pip check
# One optimizer step exercises forward, backward and evaluation on real data.
# Keep the session output in the container. Only the training result belongs in CI.
python -I -m caliper.examples.mnist --mode none --device cpu --steps 1 > /tmp/mnist.log
grep '^done ' /tmp/mnist.log
TEST

mv "$stage"/wheels/caliper-*.whl "$out/"

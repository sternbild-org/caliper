#!/bin/sh
# Stage the Python package without a wheel. Source edits stay visible through links.
#   tools/package/py_stage.sh cmake-build-X   then   PYTHONPATH=cmake-build-X/py python ...
set -eu
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BUILD="$(cd "${1:?expected a CMake build directory}" && pwd)"
# CMake records wheel.packages from pyproject.toml at configure time.
IFS= read -r source_dir < "$BUILD/python-package.txt"
cd "$ROOT/$source_dir"
PKG="$BUILD/py/${PWD##*/}"
rm -rf "$PKG"
cmake --install "$BUILD" --prefix "$BUILD/py" --component python

ln -s "$PWD/_web" "$PKG/_web"
find . -path ./_web -prune -o -type f \( -name '*.py' -o -name '*.json' \) -print |
while IFS= read -r file; do
    mkdir -p "$PKG/${file%/*}"
    ln -s "$PWD/$file" "$PKG/$file"
done

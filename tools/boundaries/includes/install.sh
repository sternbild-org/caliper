#!/bin/sh
# Pin Chromium's DEPS syntax and the diagnostic format together.
set -eu
dest=.venv/checkdeps
mkdir -p "$dest"
curl -fsSL 'https://chromium.googlesource.com/chromium/src/+archive/refs/tags/131.0.6778.85/buildtools/checkdeps.tar.gz' -o "$dest.tar.gz"
tar -xzf "$dest.tar.gz" -C "$dest"
# Gitiles sets each archive timestamp on request. Pin the Python contents
# instead. The C locale gives shasum the same file order on Linux and macOS.
cd "$dest"
export LC_ALL=C
shasum -a 256 *.py > files.sha256
echo '2899119cbfb189a06e6e96216343f3ee343ffd12a5ef1198239f464acf00578c  files.sha256' | shasum -a 256 -c -

#!/usr/bin/env bash
# Installs the SDK from a configured and built core build folder and builds
# instruments against it, each in its own build folder, the way a developer
# outside this repository would: the only link to the core is
# -DCMAKE_PREFIX_PATH=<prefix>.
#
#   tools/package/build_instruments_against_sdk.sh <core build folder> <work folder> [--require-starter] [--preset name] [instrument folder...]
#
# Without instrument folders it builds examples/hello_world, examples/mnist
# (when torch is enabled in the installed SDK), and a fresh `caliper new`
# starter project (when the caliper executable is present in the core build).
# The SDK goes to <work folder>/caliper-sdk and the builds to
# <work folder>/build/<name>. CMAKE_GENERATOR and CMAKE_BUILD_TYPE from the
# environment are honoured (the build type defaults to Release).
set -euo pipefail

if [ $# -lt 2 ]; then
    echo "usage: $0 <core build folder> <work folder> [--require-starter] [--preset name] [instrument folder...]" >&2
    exit 2
fi
core_build="$1"
work="$2"
config="${CMAKE_BUILD_TYPE:-Release}"
shift 2
# Local SDK-only builds can omit the app. CI needs the CLI and a real fixture test.
require_starter=false
if [ "${1:-}" = --require-starter ]; then
    require_starter=true
    shift
fi
preset=
if [ "${1:-}" = --preset ]; then
    preset=$2
    case "$work" in
        /*|?:/*) ;;
        *) work="$PWD/$work" ;;
    esac
    shift 2
fi
# Under Git Bash on Windows, pwd -W gives the folder as D:/a/b, which native
# programs such as cmake read without MSYS path conversion; elsewhere it fails
# and pwd gives the usual path.
root="$(cd "$(dirname "$0")/../.." && { pwd -W 2>/dev/null || pwd; })"

prefix="$work/caliper-sdk"
rm -rf "$prefix"
cmake --install "$core_build" --prefix "$prefix" --component sdk > /dev/null

if [ $# -eq 0 ]; then
    set -- "$root/examples/hello_world"
    sdk_info="$prefix/lib/cmake/caliper-sdk/caliper-sdk-info.cmake"
    if [ -f "$sdk_info" ] && grep -qE '^set\(CALIPER_TORCH_VERSION "[^"]+"\)' "$sdk_info"; then
        if [ -f "$root/examples/mnist/CMakeLists.txt" ]; then
            set -- "$@" "$root/examples/mnist"
        fi
    fi
    caliper_exe=""
    if [ -x "$core_build/caliper" ]; then
        caliper_exe="$core_build/caliper"
    elif [ -x "$core_build/caliper.exe" ]; then
        caliper_exe="$core_build/caliper.exe"
    fi
    if [ -n "$caliper_exe" ]; then
        rm -rf "$work/demo-starter" "$work/build/demo-starter"
        "$caliper_exe" new demo-starter "$work/demo-starter"
        if [ -n "$preset" ]; then
            cp "$root/examples/hello_world/CMakePresets.json" "$work/demo-starter/CMakeUserPresets.json"
        fi
        set -- "$@" "$work/demo-starter"
    elif "$require_starter"; then
        echo "The starter check requires the caliper executable." >&2
        exit 1
    fi
fi

for dir in "$@"; do
    name="$(basename "$dir")"
    echo "== $name"
    build="$work/build/$name"
    (
        if [ -n "$preset" ]; then
            export SDK_BUILD_DIR="$build" CMAKE_BUILD_TYPE="$config"
            cd "$dir"
            configure=(--preset "$preset")
            compile=(--preset "$preset")
            test_args=(--preset "$preset")
        else
            # External projects can lack presets and use the platform generator.
            configure=(-S "$dir" -B "$build" "-DCMAKE_BUILD_TYPE=$config")
            compile=("$build" --parallel)
            test_args=(--test-dir "$build" --no-tests=error --output-on-failure)
        fi
        cmake "${configure[@]}" -DCMAKE_PREFIX_PATH="$prefix"
        cmake --build "${compile[@]}"
        if { "$require_starter" && [ "$dir" = "$work/demo-starter" ]; } || [ -f "$build/CTestTestfile.cmake" ]; then
            # CTest treats the preset configuration as literal text. The caller selects the build type.
            ctest "${test_args[@]}" -C "$config" --output-junit "$build/tests.xml"
        fi
    )
    ls "$build/instruments"
done

# Setup and Build

This guide takes a contributor from a fresh clone through every Caliper build target. It covers submodules, toolchains, CMake presets, Caliper Py extensions, Caliper JS bundles, WebAssembly views, shader generation, reference generators, and local documentation builds.

## Submodule Setup

Caliper stores third-party C++ libraries as Git submodules under `third_party/`. Run `./init-submodules.sh` on macOS, Linux, or Git Bash instead of `git submodule update`. On Windows Command Prompt, run `init-submodules.bat`.

Plain `git submodule update` stops at the first submodule whose pinned commit is absent from its upstream remote. Both setup scripts update each submodule in turn. When a pinned commit is unavailable, each script falls back to the remote default branch.

Run either script once on a fresh clone. Both scripts delete `third_party/` and local build folders (`cmake-build-debug`, `cmake-build-release`, and `build`). They then restore tracked files under `third_party/`, such as `third_party/stb/`, and initialize every submodule. To fetch one submodule later without a wipe, run `git submodule update --init --recursive <submodule-path>`.

```sh
# macOS, Linux, or Git Bash
./init-submodules.sh
```

```bat
REM Windows Command Prompt
init-submodules.bat
```

## Toolchains and Dependencies

Caliper builds native C++ and Objective-C++ binaries, Python extensions, Rust shader tools, TypeScript bundles, and WebAssembly views. Each build target reads pinned versions from `CMakeLists.txt`, `cmake/Dependencies.cmake`, `.gitmodules`, `pyproject.toml`, `sdk/js/package.json`, and `web/wasm/emscripten-version.txt`. See [Packages and Dependencies](../reference/packages-and-dependencies.md) for the complete generated pin table.

### Native Toolchains

Every platform requires Git, CMake 3.20 or later, Ninja and a C++20 compiler. Preset schema 2 supports the configure, build and test commands at that minimum. Caliper App, `caliper_host_lib` and the module tests use C++20. The instrument fixtures use designated initializers. Portable libraries (`caliper_net`, `caliper_gfx`, `caliper_scene`, and `src/core/`) compile as C++17.

On macOS, build on macOS 14 (Sonoma) or later on Apple Silicon with Xcode, Command Line Tools, and `xcrun --find metal`. Every Apple binary targets macOS 14.0 (`cmake/CaliperMacOSTarget.cmake`). Set `-DCMAKE_OSX_DEPLOYMENT_TARGET=<version>` or `MACOSX_DEPLOYMENT_TARGET` to choose a different minimum version.

On Windows, build from an x64 Visual Studio 2022 (MSVC v143) developer command prompt. Install a CUDA Toolkit to compile CUDA paths and download a CUDA LibTorch archive. Without a CUDA Toolkit, CMake turns `USE_CUDA` off and uses CPU LibTorch. No preinstalled `Vulkan-Headers` package is necessary because CMake fetches `Vulkan-Headers`, `volk`, and `glslang`. At run time, the app loads the Vulkan loader (`vulkan-1.dll`) through `volk`.

On Linux aarch64, use the [Linux Training Build](#linux-training-build) for Caliper Py and the C++ sending library. This build supports headless training with CUDA.

### Language and Browser Toolchains

Language, shader, and browser builds require extra toolchains beside the C++ compiler. Rust (`cargo` and `rustc`) builds `src/compute/wgsl/` when `CALIPER_WGSL_FROM_SOURCE=ON` and compiles `tools/shaders/naga-driver/` for shader generation. Both Rust crates pin Naga `31.0.1` (`src/compute/wgsl/prebuilt.cmake`). Pass `-DCALIPER_WGSL_FROM_SOURCE=OFF` to build Caliper App without Rust.

Python 3.12 or later (`pyproject.toml`) and `uv` run Python tests, build scripts, reference generators, and documentation checks. Node.js (CI uses Node 26 in `.github/workflows/web.yml`) and `npm` build `sdk/js/` and `web/` with `esbuild` 0.28.2, TypeScript 7.0.2, and Playwright 1.65.0 (`sdk/js/package.json` and the root `package.json`). Emscripten `6.0.13` (`web/wasm/emscripten-version.txt`) compiles the WebAssembly views under `web/wasm/`.

<!-- by hand: The CMake minimum comes from cmake_minimum_required() in CMakeLists.txt. -->
| Tool or Runtime | Minimum or Pin | Scope |
|---|---|---|
| CMake | `3.20` | Caliper App, Caliper SDK, headless builder, and Caliper Py extensions. `CMakeLists.txt` declares the minimum. |
| Python | `>=3.12` | Caliper Py, scripts, tests, and docs. `pyproject.toml` declares the minimum. Use `uv` for the Python environment. |
| Node.js | `26` | Caliper JS bundles and Playwright suites use `npm`. `.github/workflows/web.yml` pins Node.js in CI. |
| Emscripten | `6.0.13` | WebAssembly views for Caliper JS. `web/wasm/emscripten-version.txt` holds the pin. |
| LibTorch | `2.5.1` | Instruments and torch adapter tests. `cmake/Dependencies.cmake` and `registry/versions.toml` hold the pin. |

<!-- by hand: This comparison combines tool choices with platform and workflow requirements. -->
| Tool or Runtime | Minimum or Pin | Scope |
|---|---|---|
| Ninja | Current release | Preset build generator and WebAssembly build |
| Xcode and Metal | macOS 14.0 or later on Apple Silicon | Native macOS app, Metal renderer, and MPS |
| Visual Studio 2022 | MSVC v143, x64 developer prompt | Native Windows app and Vulkan backend |
| Rust (`cargo`, `rustc`) | Stable toolchain | Runtime WGSL library and Naga shader generator |

### Python Environments

Users who want to install Caliper Py and optional extras follow [Installation](../introduction/installation.md). Contributors declare all Python dependencies and extras in the root `pyproject.toml` file. See [Packages and Dependencies](../reference/packages-and-dependencies.md) for the complete generated list.

Create a Python 3.12 virtual environment at the repository root with `uv`. Install the base packages and the `[test]` extra from `pyproject.toml`, which covers both `[agent]` and `[interp]`. Add `torchvision` and `nanobind` for native extensions and MNIST acceptance suites:

```sh
uv venv --python 3.12 .venv
python3 - <<'PY'
import subprocess, tomllib
with open("pyproject.toml", "rb") as f:
    proj = tomllib.load(f)["project"]
deps = [*proj["dependencies"], *proj["optional-dependencies"]["test"], "torchvision", "nanobind"]
subprocess.check_call(["uv", "pip", "install", "--python", ".venv/bin/python", "--compile-bytecode", *deps])
PY
```

The `--compile-bytecode` option makes `uv` compile `.pyc` files at install, as `pip` does by default, so the first import of each package does not compile it.

The root `pyproject.toml` defines the [optional extras](../introduction/installation.md#optional-extras), including `[site]` for browser checks. Keep `[docs]` in a separate virtual environment (`.docs-venv`) to isolate documentation checks from PyTorch and C++ builds.

## CMake Presets and Options

CMake reads the presets from `CMakePresets.json`. The table lists the public configure presets and their direct parents. Run `cmake --list-presets=all` for the configure, build and test names. Use CMake to resolve the settings for the current machine.

<!-- BEGIN generated build presets -->
| Configure Preset | Direct Parents |
|---|---|
| `release` | `native, optimized` |
| `debug` | `native` |
| `release-notorch` | `release` |
| `python` | `optimized, sccache-macos, wheel-modules` |
| `sender` | `release-notorch, wheel-modules` |
| `linux` | `release-notorch, wheel-modules, sccache` |
| `asan` | `sanitize, release` |
| `asan-notorch` | `asan, release-notorch` |
| `macos-asan` | `asan, sanitize-macos` |
| `linux-asan` | `asan-notorch, sanitize-linux` |
| `tsan` | `sanitize, release` |
| `tsan-notorch` | `tsan, release-notorch` |
| `macos-tsan` | `tsan, sanitize-macos` |
| `linux-tsan` | `tsan-notorch, sanitize-linux` |
| `wgsl` | `release-notorch` |
| `membership` | `release-notorch` |
| `membership-linux` | `membership` |
| `membership-fallback` | `membership` |
| `macos` | `release, sccache-macos` |
| `macos-debug` | `debug, sccache-macos` |
| `windows` | `release, sccache` |
| `package` | `optimized` |
<!-- END generated build presets -->

Configure and build the release target from the repository root. On macOS the binary lands at `cmake-build-release/caliper`, and on Windows it lands at `cmake-build-release\caliper.exe`.

```sh
cmake --preset release
cmake --build --preset release
```

The `release`, `release-notorch` and `debug` presets enable tests, which use `examples/hello_world` and, with LibTorch, `examples/mnist` as fixtures.
To build the example instruments without tests, set `CALIPER_BUILD_INSTRUMENTS=ON`.
External C++ instruments use an installed Caliper SDK (`cmake --install cmake-build-release --prefix <prefix> --component sdk`).
See [Hello World](../instruments/hello-world.md) and [Caliper SDK Package](../instruments/sdk-package.md).

The tables show the declared defaults and initial cache values. Preset settings, platform defaults, and tool detection can change the effective values.

<!-- BEGIN checked build options -->
| Option | Declared Default | Effect |
|---|---|---|
| `CALIPER_STATIC_CRT` | `OFF` | Uses MSVC `/MT` instead of the default dynamic `/MD` runtime |
| `USE_CUDA` | `ON` | Enables CUDA support when a toolkit exists (turns `OFF` otherwise) |
| `BUILD_TESTS` | `OFF` | Registers the doctest, Python, and boundary suites in CTest. The `native` preset sets it to `ON`. |
| `CALIPER_WITH_TORCH` | `ON` | Resolves LibTorch 2.5.1 for instruments, Caliper SDK metadata, and Torch tests by default. The `release-notorch` preset sets it to `OFF`. |
| `CALIPER_BUILD_INSTRUMENTS` | `OFF` | Builds `examples/hello_world` and (with LibTorch) `examples/mnist` in the core tree |
| `CALIPER_BUILD_VIEWER` | `ON` | Builds Caliper Viewer (`caliper-viewer`) on macOS |
| `CALIPER_BUILD_EXAMPLES` | `ON` | Builds `examples/embed_host` |
| `CALIPER_BUILD_PYTHON` | `OFF` | Builds the nanobind Caliper Py extensions under `sdk/python/` |
| `CALIPER_PACKAGE_BUILD` | `OFF` | Omits local source and build-tree fallback paths for distributable packages |
| `CALIPER_WGSL_DOWNLOAD` | `OFF` | Downloads the SHA-256 pinned `caliper_wgsl` archive from `CALIPER_WGSL_URL` |
| `CALIPER_WGSL_FROM_SOURCE` | `OFF` | Builds `caliper_wgsl` with `cargo` via `src/compute/wgsl/build_library.py`. The `native` preset sets it to `ON`. |
<!-- END checked build options -->

The next two defaults depend on the platform.

<!-- by hand: CMakeLists.txt sets USE_MPS and _caliper_builder_default inside platform conditions. -->
| Option | Declared Default | Effect |
|---|---|---|
| `USE_MPS` | `ON, OFF` | Enables Apple Silicon MPS support. Defaults to `ON` on macOS with Metal. |
| `CALIPER_WITH_BUILDER` | `${_caliper_builder_default}` | Builds `src/core/`, Caliper MCP (`caliper-mcp`), builder UI, and DuckDB `json` extension. Defaults to `OFF` on Windows and `ON` elsewhere. |

These cache entries have fixed initial values.

<!-- BEGIN checked build cache -->
| Variable | Initial Value | Purpose |
|---|---|---|
| `CALIPER_TEST_TIMEOUT_SCALE` | `1` | Factor for waits inside tests (sanitizer builds) |
| `CALIPER_TOP_LAYER` | `app` | Includes the named [layer](system-architecture.md#layers) and its prerequisites. Use `compute` for the SDK and sender without a host. |
| `CALIPER_WGSL_LIBRARY` | `""` | Uses a prebuilt `libcaliper_wgsl.a` or `caliper_wgsl.lib` directly |
| `CALIPER_WGSL_URL` | `""` | Release folder of the prebuilt `caliper_wgsl` archives |
| `CALIPER_BUILDER_TEST_PYTHON` | `""` | Python interpreter for loader, session, and Caliper AI (`caliper-agent`) tests. CMake detects the interpreter when the value is empty. |
<!-- END checked build cache -->

Other entries depend on test conditions, the build folder or the environment.

<!-- by hand: CMakeLists.txt, tests/CMakeLists.txt and cmake/Dependencies.cmake use conditions or variable references for these entries. -->
| Variable | Initial Value | Purpose |
|---|---|---|
| `CALIPER_SDK_PROBE_DIR` | `${CMAKE_BINARY_DIR}/sdk-probe` | Work folder of the `caliper_sdk_install` test |
| `CALIPER_EMBED_PROBE_DIR` | `${CMAKE_BINARY_DIR}/embed-probe` | Work folder of the `caliper_embed_install` test |
| `CALIPER_ACCEPTANCE_PYTHON` | `""` | Python interpreter with `torch` and Caliper Py for acceptance and runner tests. If empty, CMake uses the builder test interpreter or the Python interpreter that it finds. |
| `CALIPER_PACKAGED_STAGED` | `""` | A staged `Caliper.app` that holds its caliper wheel, for the packaged-app acceptance |
| `CALIPER_PACKAGED_WHEEL` | `""` | A prebuilt caliper wheel for the packaged-app acceptance |
| `CALIPER_SOURCE_CACHE_DIR` | `$ENV{CALIPER_SOURCE_CACHE_DIR}` | Shared folder for downloaded dependency archives. By default, each build folder downloads its own archives. |
| `CALIPER_TORCH_DIR` | `$ENV{CALIPER_TORCH_DIR}` | Uses a local LibTorch root or CMake prefix and skips the shared-cache download |
| `CALIPER_LIBTORCH_CACHE_DIR` | `$ENV{CALIPER_LIBTORCH_CACHE_DIR}` | Sets the shared LibTorch cache folder across checkouts and worktrees. The fallback is `~/.cache/caliper/libtorch`. |
| `CALIPER_CPP_PROBE_DIR` | `${CMAKE_BINARY_DIR}/cpp-probe` | Work folder of the `caliper_cpp_install` test |

When `CALIPER_BUILDER_TEST_PYTHON` is empty, `src/core/CMakeLists.txt` probes `src/agent/sidecar/.venv`, `.venv`, and `CALIPER_ACCEPTANCE_PYTHON` in order. It selects the first interpreter that imports `numpy`, `pydantic_ai`, `anthropic`, `openai`, `pytest`, and `acp.schema`. When you pass `-DCALIPER_BUILDER_TEST_PYTHON` explicitly, CMake stops at configure time if any package is absent. Pass both variables together to match the macOS CI lane.

```sh
cmake --preset release \
  -DCALIPER_ACCEPTANCE_PYTHON="$PWD/.venv/bin/python" \
  -DCALIPER_BUILDER_TEST_PYTHON="$PWD/.venv/bin/python"
cmake --build --preset release
```

### Workflow Commands

Run the commands from the repository root. The hosted native builds use `sccache`. The `linux` preset uses the local Cargo cache. The [test guide](testing.md#sanitizers-and-thread-safety) gives the sanitizer prerequisites and report paths.

The Python jobs use the wheel options from `pyproject.toml`. Set `WHEEL_BUILD_PYTHON` to `ON`, `WHEEL_BUILD_TESTS` to `OFF` and `WHEEL_WITH_TORCH` to `OFF` in the environment. Set `TEST_PYTHON` to the absolute path of the interpreter with nanobind. The Mac Python modules use the WGSL library from the release build. For the agent and acceptance tests, set `AGENT_PYTHON` to the path of the agent interpreter. The hosted job also supplies the paths of the three external probes.

<!-- by hand: Each command combines a preset with prerequisites or paths that the caller supplies. -->
| Group | Command |
|---|---|
| Mac release | `cmake --preset macos -DCALIPER_ACCEPTANCE_PYTHON="$TEST_PYTHON" -DCALIPER_BUILDER_TEST_PYTHON="$TEST_PYTHON" -D_CALIPER_CI_AGENT_TEST_PYTHON:INTERNAL="$AGENT_PYTHON" && cmake --build --preset release && ctest --preset macos` |
| Mac debug | `cmake --preset macos-debug && cmake --build --preset debug` |
| Windows | `cmake --preset windows && cmake --build --preset release && ctest --preset windows` |
| Mac Python modules | `cmake --preset python -DPython_EXECUTABLE="$TEST_PYTHON" && cmake --build --preset python` |
| Linux sender | `cmake --preset sender && cmake --build --preset sender && ctest --preset sender` |
| Linux CPU modules | `cmake --preset linux -DPython_EXECUTABLE="$TEST_PYTHON" && cmake --build --preset linux && ctest --preset linux-modules` |
| Linux controls after the CPU build | `ctest --preset linux-controls` |
| Linux thread stacks after the CPU build | `ctest --preset linux-stacks` |
| Linux CLI after the CPU build | `ctest --preset linux-cli` |
| Linux keyring after the CPU build | `ctest --preset linux-keyring` |
| Linux shaders after the CPU build | `ctest --preset linux-wgsl` |
| Linux wheel targets after configuration | `cmake --build --preset linux-python --target $(python -c 'from tools.package.package_linux import linux_wheel_modules as modules; print(*modules())')` |
| Agent after the release build | `cmake --build --preset agent && ctest --preset agent` |
| Long tests after the release build | `ctest --preset long` |
| Native fixtures for browser comparisons | `ctest --preset parity` |
| One acceptance test | `ctest --preset acceptance -R "^${suite}$"` |
| WGSL archive | `cmake --preset wgsl -DCALIPER_WGSL_LIBRARY="$library" && cmake --build --preset wgsl && ctest --preset wgsl` |
| Shader cases on the Mac | `cd tests/support/shaders && cmake --preset colormaps && cmake --build --preset colormaps` |
| Standalone Python sender | `"$TEST_PYTHON" tools/package/build_netio.py` |
| Mac package targets | `cmake --preset package && cmake --build --preset package-app && cmake --build --preset package-cpp` |
| Hello World with the installed SDK | `tools/package/build_instruments_against_sdk.sh cmake-build-release "$work" --preset sdk examples/hello_world` |
| AddressSanitizer | `tools/sanitizers/sanitize.sh "$PWD" asan build && tools/sanitizers/sanitize.sh "$PWD" asan test-cpu` |
| ThreadSanitizer | `tools/sanitizers/sanitize.sh "$PWD" tsan build && tools/sanitizers/sanitize.sh "$PWD" tsan test-cpu` |

The Python sender uses `netio` with Ninja. For the Mac package, export `PACKAGE_BUILD_DIR` to the absolute path of the build folder. Export `MACOSX_DEPLOYMENT_TARGET` with the value of `MACOS_MIN_VERSION` in `tools/package/package_macos.py`. For Hello World, build the release targets first. Set `work` to an empty work folder. The SDK script installs a private copy there and runs the fixture tests.

For the shader cases, export `RUNNER_TEMP` to a writable work folder. For the WGSL archive, set `library` to the full path of the static library. For acceptance, set `suite` to one entry from the Build job.

The Mac release preset lists the individual tests because no label selects the same group. The `acceptance` label would also exclude `caliper_automatic_launch_acceptance`. The `draw_parity` label includes two other long tests. The `agent` preset selects an entry without a label.

The membership check uses `cmake --preset membership` on the Mac and Windows. On Linux it runs `cmake --preset membership-linux` and then `cmake --preset membership-fallback` in the same folder.

### LibTorch Cache and FetchContent Pins

The `caliper` executable, `libcaliper`, and `embed_host` never link LibTorch. Targets such as `mnist_train`, Torch tests, and C++ instruments that use Torch link it.

LibTorch 2.5.1 is the default archive version. An explicit prefix can supply a different version. When `CALIPER_WITH_TORCH=ON`, `cmake/Dependencies.cmake` resolves LibTorch `2.5.1` in a fixed order:

1. **`CALIPER_TORCH_DIR`:** Set this CMake cache variable or environment variable to use a local LibTorch prefix and skip all downloads. It accepts a LibTorch root, `torch.utils.cmake_prefix_path` from pip, a conda prefix, or a source build.
2. **Shared cache:** Otherwise, CMake downloads the archive once into `~/.cache/caliper/libtorch/<version>-<platform>-<flavor>`. Set `CALIPER_LIBTORCH_CACHE_DIR` as a CMake cache variable or environment variable to move the cache root.
3. **Linux aarch64:** PyTorch publishes no pinned LibTorch archive for Linux aarch64. Set `CALIPER_TORCH_DIR` to the prefix of a PyTorch wheel or source build, or set `CALIPER_WITH_TORCH=OFF`.

CMake checks `share/cmake/Torch/TorchConfig.cmake` before it downloads. A directory lock (`file(LOCK ... DIRECTORY)`) prevents races across parallel configures, and extraction stages into a temporary folder before rename. CMake verifies SHA-256 digests on macOS arm64, Windows Release CPU, and Linux CPU archives.

<!-- by hand: The dependency script selects each archive and builds its cache path. No declaration lists these choices by platform. -->
| Platform | Archive Selection | Cache Entry |
|---|---|---|
| macOS (Apple Silicon) | Prebuilt `libtorch-macos-arm64-2.5.1.zip` with MPS support | `2.5.1-macos-arm64-cpu/` |
| Windows | Separate Release or Debug zip for the selected CUDA or CPU variant | `2.5.1-win-x64-<variant>-release/` or `2.5.1-win-x64-<variant>-debug/` |
| Linux (x86_64) | Prebuilt C++11 runtime CPU or CUDA zip | `2.5.1-linux-x86_64-<variant>/` |
| Linux (aarch64) | No prebuilt zip. Pass a pip wheel or source build through `CALIPER_TORCH_DIR`. | None |

With `USE_CUDA=ON`, `cmake/Dependencies.cmake` matches the CUDA Toolkit version to a LibTorch archive. CUDA 12.4 or newer selects `cu124`, 12.1 or newer selects `cu121`, and 11.8 or newer selects `cu118`. Any older toolkit falls back to `cpu` and sets `USE_CUDA=OFF`. Each variant and Windows build type uses its own cache entry, thus variant switches reuse or fetch without folder deletion.

CMake fetches extra source packages with `FetchContent` at configure time: `doctest` (`v2.5.3`), `tomlplusplus` (`v3.4.0`), `nlohmann_json` (`v3.11.3` with the builder), and `luau` (`0.748` for UI pieces and `web/wasm`). On Windows, `cmake/Dependencies.cmake` also fetches `zlib` (`v1.3.1`), static `curl` (`8.11.1` with Schannel TLS), and `Vulkan-Headers`, `volk`, and `glslang` at `vulkan-sdk-1.3.290.0`.

`cmake/SternbildTokens.cmake` fetches the Sternbild design token package (`packages/sternbild-tokens-c`), pinned to tag `design-v2.1.0` and commit `2ee7639ff8fb3cd0e0d7a846826f92e58e90fb99`. CMake downloads the archive of that commit and checks its SHA-256 hash, which `cmake/Dependencies.cmake` holds. It provides `sternbild::tokens` plus the house fonts. Later configures of the build directory reuse the unpacked copy offline. For an offline initial configure, pass `-DFETCHCONTENT_SOURCE_DIR_STERNBILD_TOKENS=<path>` to a local checkout at that exact commit.

Every `FetchContent` download is an archive with a hash. To share the archives between build directories, set the environment variable or CMake variable `CALIPER_SOURCE_CACHE_DIR` to a folder. CMake then downloads each archive once into that folder and every build directory unpacks it from there. CI sets this variable. It is optional and has no default.

## Caliper Py Extensions and Caliper Viewer

On macOS, the wheel includes `_native`, `_live`, `_netio`, `_producer`, and `caliper/bin/caliper-viewer`. Each extension exports only its `_PyInit_*` symbol to prevent static DuckDB symbol collisions with other wheels.

The Linux wheel includes `_netio` for network streams, `_live` for local sessions, and `_producer` for headless GPU programs. It also includes the Python modules, the MNIST example, the Caliper JS bundles, and the agent's JSON data files. Both wheels include the optional WebAssembly views when those files are present at build time.

Use `tools/package/build_netio.py` to build `caliper._netio` on its own for `caliper.serve()` or `src/protocol/net/`.
The script configures `sdk/python/netio/CMakeLists.txt` and builds the sender and its device adapter without DuckDB.
It copies `_netio` into `sdk/python/caliper/` and any installed package.
The [sanitizer builds](testing.md#sanitizers-and-thread-safety) run the wire and socket tests in `caliper_net_tests`.

```sh
.venv/bin/python tools/package/build_netio.py
```

`pyproject.toml` builds wheels through `scikit-build-core` in a persistent `build/{wheel_tag}` directory. It configures with `CALIPER_WITH_BUILDER=ON`, `CALIPER_WITH_TORCH=OFF`, and `BUILD_TESTS=OFF`. The Linux wheel also sets `CALIPER_WITH_SECRET_SERVICE=OFF`. Its modules have no key store, thus the wheel needs no libsecret headers. It also sets `CALIPER_WITH_VULKAN=OFF`, because the GPU programs of a script run as CUDA kernels. The Linux build needs the WGSL compiler, which is on by default for this wheel. It needs no CUDA toolkit. On macOS, the build also compiles DuckDB and the dependencies of the Metal extensions.

On macOS, run `tools/package/py_stage.sh` after you build the extensions and `caliper-viewer`. The script installs the CMake component `python` into `<build-dir>/py`. It links the Python source files, JSON data and web assets from `sdk/python/caliper` into the package. Run the script again after you rebuild a binary or add a module.

```sh
cmake --preset release-notorch -DCALIPER_BUILD_PYTHON=ON -DPython_EXECUTABLE="$PWD/.venv/bin/python"
cmake --build --preset release-notorch --target _native _live _netio _producer caliper-viewer
tools/package/py_stage.sh cmake-build-notorch
PYTHONPATH=cmake-build-notorch/py .venv/bin/python -c "import caliper.examples.mnist, caliper._netio, caliper._producer"
```

When you need `_producer` beside a full `release` build, configure a second persistent folder (`cmake-build-python`). Pass `-DCALIPER_WITH_TORCH=OFF`, `-DCALIPER_BUILD_PYTHON=ON`, and `-DCALIPER_WGSL_LIBRARY="$PWD/cmake-build-release/caliper-wgsl/source/lib/libcaliper_wgsl.a"`. That separate directory leaves `cmake-build-release` untouched, avoids a second Cargo build of `caliper_wgsl`, and preserves DuckDB objects across builds. Copy `_producer`, `_native`, and `_live` into `sdk/python/caliper/` beside `_netio` to test with `PYTHONPATH=sdk/python`. See [Caliper Py Reference](../python/caliper-lib-api.md) and [Testing](testing.md) for Python test commands.

## Linux Arm64 Wheel

Use a clean checkout with its submodules on Linux arm64. Install Docker, Python, CMake, Ninja and the [Emscripten toolchain](#webassembly-views). Run this command from the repository root.

```sh
tools/package/linux-wheel.sh dist
```

The script builds the WebAssembly views, then builds Caliper Py in a manylinux container. A separate Python container receives only the wheel. It installs Caliper Py and imports `caliper._netio`, `caliper._live` and `caliper._producer` without PyTorch. Then it installs the `examples` extra from the PyTorch CPU index and runs one MNIST step with `--mode none`.

After the check passes, the script puts the wheel in `dist/`. The check needs no CUDA toolkit. For CUDA training, see [Linux Training Build](#linux-training-build).

## Linux Training Build

On the NVIDIA DGX Spark, use the CUDA toolkit and driver that ship with DGX OS. The training build uses CMake 3.25 or later and Ninja. On Linux, CMake uses an archive rescan group for DuckDB when the linker supports it. On Ubuntu 24.04, install the build packages, including the X11, Wayland, and OpenGL headers that the GLFW configuration uses.

```sh
sudo apt-get install build-essential cmake ninja-build git pkg-config \
  python3-dev zlib1g-dev libcurl4-openssl-dev libssl-dev libgl-dev \
  libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev \
  libwayland-dev wayland-protocols libxkbcommon-dev \
  libsecret-1-dev
```

The agent key store uses the headers of libsecret 0.19 or later from `libsecret-1-dev`. The app loads libsecret at run time when the system has it. Configure with `-DCALIPER_WITH_SECRET_SERVICE=OFF` to build without libsecret, and the app then keeps no key.

Only the `builder_agent_secret_service` test needs the `gnome-keyring` and `dbus-daemon` packages. If either daemon is missing at configuration time, CTest reports this test as skipped. With `CALIPER_WITH_SECRET_SERVICE=OFF`, CMake omits this test. The `builder_agent` tests run in both builds.

Install Rust and `uv` and make both tools available on your path. Create a Python 3.12 environment after you initialize the submodules on a fresh checkout.

The installed wheel metadata confirms the tested versions and platform. The CPython 3.12 wheels for aarch64 use Torch `2.15.0+cu132` and TorchVision `0.29.1+cu132`. The same Torch install supplies the CMake package for the C++ trainer. See the [Torch](https://download.pytorch.org/whl/cu132/torch/) and [TorchVision](https://download.pytorch.org/whl/cu132/torchvision/) wheel indexes.

```sh
uv venv --python 3.12 .venv
. .venv/bin/activate
uv pip install --index-url https://download.pytorch.org/whl/cu132 \
  torch==2.15.0+cu132 torchvision==0.29.1+cu132
uv build --wheel
uv pip install dist/caliper-*.whl
```

Check the three native modules in the installed wheel. This command does not need a display.

```sh
python -I -c "from caliper import _netio, _live, _producer; print(_producer.ABI_VERSION)"
```

The producer reports ABI 6. GPU programs need the NVRTC library that PyTorch installs, and they need no Vulkan driver. See [Linux CUDA Inputs](../agents/gpu-programs.md#linux-cuda-inputs) for the tensors that a program can read.

The Python and C++ commands below use the settings from the measured MNIST runs on the NVIDIA GB10. Each run uses 80 steps, a probe every five steps, and a pace of 0.05 seconds. Python holds in the optimizer pre-hook before the weight update. C++ sleeps after each step.

Run the installed example from a directory outside the checkout. It downloads the MNIST data if necessary. In `--mode app`, the trainer waits for a viewer.

```sh
python -m caliper.examples.mnist --mode app --device cuda \
  --steps 80 --probe-every 5 --pace 0.05
```

Open the private stream link from the trainer's terminal in a browser on the same machine. Check that `embedding` shows a scatter plot colored by digit class and that the trainer prints `done`. Keep the link out of shell arguments and shared logs. Use `--mode none` to train without a viewer.

For a payload check, subscribe to `embedding` and decode its point and label arrays. The probe uses the first `--probe-size` images from the MNIST test split, up to the size of that split. Confirm that the snapshot has one finite three-coordinate point per probe image and ten classes. Compare the label array in order with the test labels for those images. Use `accuracy` frame counts only to check transport activity.

From the checkout, build and install the C++ sending library into a local prefix. Pass the Torch wheel's CMake prefix to the release preset and to the standalone MNIST build.

```sh
torch_prefix=$(python -c 'import torch; print(torch.utils.cmake_prefix_path)')
caliper_prefix="$PWD/cmake-build-release/cpp-install"

cmake --preset release -DUSE_CUDA=ON -DCALIPER_TORCH_DIR="$torch_prefix"
cmake --build --preset release --target caliper_cpp
cmake --install cmake-build-release --component cpp --prefix "$caliper_prefix"

cmake -S examples/mnist -B cmake-build-mnist -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCALIPER_MNIST_CPP_ONLY=ON \
  -DCMAKE_PREFIX_PATH="$caliper_prefix;$torch_prefix"
cmake --build cmake-build-mnist --target mnist_train
```

The C++ example can use the MNIST data cache from the Python example. From the checkout, pass the bundled viewer files to the C++ sender with `--assets`.

```sh
./cmake-build-mnist/mnist_train --mode app --device cuda \
  --steps 80 --probe-every 5 --pace 0.05 --assets "$PWD/sdk/python/caliper/_web"
```

Open the private stream link in the local browser. Apply the same `embedding` payload check and confirm that the trainer prints `done`. Both senders send the snapshot after the copies of the CUDA embedding points and labels to host memory end.

## Caliper JS, WebAssembly, and Shader Builds

Caliper JS assets and graphics-layer shaders use dedicated generator scripts so standard C++ and Python builds need neither Node.js nor Emscripten.

### Caliper JS Bundles

[Source Boundaries](ci.md#source-boundaries) lists the separate tools for import checks.
After a dependency update in `tools/boundaries/web/`, run `node tools/boundaries/web/lock.mjs` from the repository root.
This removes personal links from package metadata and keeps the integrity data for `npm ci`.

The root npm workspace builds Caliper JS before Caliper Web because the viewer page needs the element bundle.
Run `npm ci` at the repository root to install the shared tools from one lock file.
Use `npm run build -w sdk/js` to build the elements, notebook widgets and replay bundle in `build/js/dist/`.
Use `npm run build -w web` to assemble the pages with those bundles.
Only `tools/colors/shared_colors.py --write` updates the generated palette. Use `python3 tools/colors/shared_colors.py --check` to detect drift.
The WebAssembly module has a separate build in `web/wasm/`.

`tools/package/build_web.py` runs `npm ci` and `npm run build` at the repository root. It then copies `caliper-view.js`, `caliper-widget.js`, `caliper-controls-widget.js`, `index.html`, and `blueprint.html` into `sdk/python/caliper/_web/`. Those five bundles stay committed so Python users need no Node.js, and CMake embeds `sdk/python/caliper/_web/blueprint.html` into `caliper_blueprint_page`.

```sh
python3 tools/package/build_web.py
python3 tools/package/build_web.py --check --no-install
```

Pass `--check` to exit with status 1 on drift without edits. Pass `--no-install` after `npm ci` at the repository root. The script leaves the three WebAssembly files in `sdk/python/caliper/_web/` untouched.

### WebAssembly Views

The Emscripten project in `web/wasm/` compiles Caliper's C++ view layer (`caliper_view_layer`, `caliper_wire`, and `caliper-views`) to WebAssembly with WebGPU via `--use-port=emdawnwebgpu`. See `web/wasm/README.md` for architecture, memory budgets, and Playwright checks.

Two scripts place the three git-ignored outputs (`caliper-views-loader.js`, `caliper-views.js`, and `caliper-views.wasm`) into `sdk/python/caliper/_web/` and any installed `caliper` package.

```sh
# Build locally with Emscripten 6.0.13 (or set EMSDK=<emsdk-dir>)
python3 tools/package/build_wasm.py

# Download CI artifact or latest release asset without Emscripten
python3 tools/package/fetch_wasm.py
```

`tools/package/build_wasm.py` requires the exact Emscripten version in `web/wasm/emscripten-version.txt` (`6.0.13`) unless you pass `--any-version`. It supports `--config Debug`, `--build-dir <dir>`, `--out <dir>`, and `--no-copy`. `tools/package/fetch_wasm.py` uses only the Python standard library. It downloads the `caliper-views` CI artifact for the current commit when `GITHUB_TOKEN` or `GH_TOKEN` is set. Otherwise, it falls back to `caliper-views.zip` from a release (`--release [TAG]`, `--commit <sha>`). Without these files, the custom elements draw with Canvas 2D TypeScript views, while CI wheel builds fail (`sdk/python/check_web_views.cmake`). **Open in browser** in Caliper App opens no page and names `python3 tools/package/build_wasm.py`. An app bundle copies the files at its build, thus build the app again after the script.

The Release build runs the Closure Compiler of the SDK over the JavaScript glue. On Linux arm64 this compiler runs on Java and needs Java 21 or later. The `emscripten` action of the repository installs it on a hosted Linux arm64 runner.

### WGSL Shader Generation

The graphics-layer shaders under `src/gpu/shaders/` live in WGSL and register in `src/gpu/shaders/manifest.json`. After any WGSL or manifest edit, run `tools/shaders/generate.py`. The script builds `tools/shaders/naga-driver/` (pinned to Naga `31.0.1`) and writes committed WGSL, MSL, and SPIR-V headers into `src/gpu/shaders/generated/`. It also writes `uniforms.h`, `programs.h`, `programs_metal.h`, `programs_vulkan.h`, `programs_webgpu.h`, and `programs.json`.

```sh
python3 tools/shaders/generate.py
python3 tools/shaders/generate.py --check
```

Pass `--check` to verify byte-exact agreement with committed files, or `--driver <exe>` to reuse a prebuilt `caliper-naga-driver`. Because generated shader headers stay committed, standard C++ builds need no Rust for built-in shaders.

## Code Navigation

`tools/navigation/code_lookup.py` asks a language server for the references, the callers and the definition of a symbol. A text search cannot tell two symbols with the same name apart. The file extension selects clangd, Pyright or the TypeScript server. Each call starts its own server for the checkout that holds the file and stops it at the end.

### Language Server Setup

Each language has one condition:

- **C++.** Configure the `release` preset and then run `python3 tools/navigation/code_lookup.py index`. The configure step writes the compilation database `cmake-build-release/compile_commands.json`, and no build is necessary. The root `.clangd` file names this folder. On macOS, Xcode supplies `clangd`.
- **Python.** Install the npm package `pyright`, which supplies `pyright-langserver`. Pyright reads `[tool.pyright]` in `pyproject.toml`. It finds Caliper Py in `sdk/python/` and its dependencies in `.venv/`.
- **TypeScript.** Run `npm ci` at the repository root, which installs the compiler in `node_modules/`. The server answers only from the projects of its open files. Thus the command opens one source for each `tsconfig.json`.

The table gives the cost for C++ on a Mac with an M5 Max processor, measured on 23 December 2026. LibTorch was already in the shared cache. The first download of LibTorch adds 273 MB there.

<!-- by hand: The values are measurements of one machine on one date. No source declares them. -->
| Step | Time | Space |
|---|---|---|
| First configure step | 46 s | 160 MB in the build folder |
| Later configure step | 5 to 10 s | None |
| First index with six threads | 145 s | 122 MB in the build folder and 3.7 GB of memory |
| Index after an edit of one header | 10 s | None |
| One lookup with two threads | 4 s | None |

Run `index` again after a merge of `main`. A lookup also indexes each changed file, but it uses only two threads. Set `--threads` to change the thread count of `index`. The index is in `cmake-build-release/.cache/clangd/index/`. A Python or TypeScript lookup needs no index and takes at most two seconds.

An editor uses the same settings with the repository root as its workspace root. Start its TypeScript server with `node_modules/.bin/tsc --lsp --stdio`. To use another preset in an editor, pass `--compile-commands-dir=<build-folder>` to its clangd.

### Symbol Lookup

The commands `refs`, `callers` and `def` take a file, a line and a column. Lines and columns start at one, and the column points into the name. Each result gives the path, line, column and source text. A position without a symbol is an error. For a name search, use `symbol NAME --language LANG` with `cpp`, `python` or `typescript`.

```sh
python3 tools/navigation/code_lookup.py refs src/protocol/base/app_paths.h 43 13
```

`refs` gives the declaration and each use that the server resolves. Three kinds of use stay out of the result:

- Code that the configuration does not compile, such as the Vulkan and CUDA sources on a Mac.
- A member of a Python object whose type Pyright cannot find, such as a parameter without an annotation.
- A word in a comment or a string, and a name that a macro builds.

Thus `refs` also counts the other lines that hold the word in files of the same language. It names the `git grep` command that shows them. Read these lines before you change or remove a symbol.

`callers` adds the name of the function around each call. For a C++ member field it names the function around each use, and these functions include each one that writes the field. It can leave out a call outside a function and a function that is an argument. Use `refs` for the full list.

### Code Operations

`diagnose` shows the errors and warnings for the file on disk without a build. It returns status 1 if the file has an error. It cannot find link errors. The configuration must compile a C++ source, because clangd guesses the flags of another source and reports false errors.

```sh
python3 tools/navigation/code_lookup.py diagnose src/core/blueprint/annotation.cpp
```

`fix-includes` lists the missing and unused includes of a C or C++ file with the change that clangd proposes. It writes nothing, because clangd can propose a private platform header for a name that a public header supplies. Both diagnostic commands use a temporary clangd configuration with strict include checks. Only `fix-includes` reports those findings. The editor keeps its own settings.

```sh
python3 tools/navigation/code_lookup.py fix-includes src/protocol/net/http_door.cpp
```

`unused` lists the uses outside declarations and definitions. It returns status 0 only if the server finds no use and no other line of the same language holds the word. A name that code constructs from strings and a call from another language can still escape it.

```sh
python3 tools/navigation/code_lookup.py unused src/protocol/base/app_paths.h 43 13
```

`rename` applies the edits of the server and prints the edit count for each file. Then a word search of all tracked files lists each line that keeps the old name as `not changed`. Check these lines. Code for another platform, untyped Python code, comments, documentation and export aliases can need an edit by hand.

```sh
python3 tools/navigation/code_lookup.py rename src/compute/gfx/core.cpp 244 20 kHandleGenerationLimit
```

For syntax searches, `sgconfig.yml` maps `.h` and `.inc` to C++ in ast-grep. It cannot resolve names or expand macros.

### File Moves

`tools/navigation/move_files.py` reads a rules file with three tab-separated fields per line. The first `file` or `prefix` match sets the destination. A prefix ends with a slash on both sides. A `rename` rule uses a regular expression on the complete destination path. A path without a match stays in place.

```text
file	src/core/old.h	src/core/types/value.h
prefix	tests/old/	tests/new/
```

Keep the rules file outside the checkout or commit it before the move. Preview the paths, then use `--apply` in a clean checkout. The command stages the moves and updates literal paths in includes, CMake files, documentation, test lists and TypeScript imports. Check the staged diff for paths that code constructs from parts.

```sh
python3 tools/navigation/move_files.py ../rules.tsv
python3 tools/navigation/move_files.py ../rules.tsv --apply
git diff --cached
```

### Module Lookup

Use the [documentation environment](#reference-generation-and-documentation-preview) for `tools/navigation/module_map.py`. The command accepts a path or a unique module name. It lists the layer, targets, test commands and documentation pages that name paths in the module. The compilation database identifies targets that compile files in the module.

The map lists CTest entries by registration site, test executable or script. A shared executable can include tests for other modules. The map also lists Python tests and the tests of each npm workspace by folder. A configured checkout needs no build for the full map. Without a configured checkout, the layer, the pages and the tests by folder remain available.

```sh
.docs-venv/bin/python tools/navigation/module_map.py show src/core/session
```

Add `--json` to the lookup or module command for use in a script. Use `all --json` in place of `show PATH` for all modules. Without a compilation database, `targets` is `null` and the list of tests excludes CTest entries.

## Unused Code Checks

Use the Python environment of the checkout. Install the pinned tools and run the [CI checks](ci.md#unused-code) from the repository root.

```sh
uv pip install --group unused
python tools/ci/check_unused_python.py
npm ci
npm run unused
```

For the full Vulture report, run `git ls-files -z '*.py' | xargs -0 python -m vulture`.
The `coverage` dependency group supplies coverage.py for Python runs.

To export a target list, request the CMake codemodel before you configure the build.
For example, these commands export the native list for one platform.

```sh
mkdir -p cmake-build-notorch/.cmake/api/v1/query
touch cmake-build-notorch/.cmake/api/v1/query/codemodel-v2
cmake --preset release-notorch
python tools/ci/check_cmake_membership.py --build cmake-build-notorch > native.txt
```

Use `--check` with the path lists from all platforms and WebAssembly.
A single list omits files that only another platform uses.

## Reference Generation and Documentation Preview

The table lists the full pages from registry handlers and the inputs for [Piece Format](../reference/piece-format.md) and [UI Call Card](../reference/ui-call-card.md).
The registry generator also writes command files from `registry/commands.toml`.
The piece generator uses `src/protocol/caliper_codes.gen.h` when the file exists.
[Generated Files and Manual Mirrors](code-conventions.md#generated-files-and-manual-mirrors) lists the other generated files.

<!-- by hand: The argument parsers in tools/registry/registry.py and tools/docs/generate_piece_reference.py specify the write option inside functions. -->
| Command | Generated File | Canonical Source |
|---|---|---|
| `python3 tools/registry/registry.py --write` | `docs/reference/naming.md` | `registry/names.toml` |
| `python3 tools/registry/registry.py --write` | `docs/reference/limits.md` | `registry/limits.toml` |
| `python3 tools/registry/registry.py --write` | `docs/reference/refusal-codes.md` | `registry/codes.toml` |
| `python3 tools/registry/registry.py --write` | `docs/reference/mcp-commands.md` | `registry/commands.toml` |
| `python3 tools/docs/generate_piece_reference.py --write` | `docs/reference/piece-format.md, docs/reference/ui-call-card.md` | `src/compute/programs/piece.h, src/compute/programs/pieces.h, src/protocol/caliper_codes.gen.h, src/compute/programs/piece_checks.cpp, src/core/blueprint/schema/caliper-blueprint-v4.schema.json, src/runtime/interface_engine/ui_defs.d.luau, src/runtime/interface_engine/ui_colormap.cpp` |

The `mkdocs-gen-files` plugin builds [Packages and Dependencies](../reference/packages-and-dependencies.md) during `mkdocs build` through `docs-theme/gen_packages_reference.py` and `tools/docs/generate_packages_reference.py`. It reads `pyproject.toml`, `.gitmodules`, `cmake/Dependencies.cmake`, `sdk/js/package.json`, and `web/wasm/emscripten-version.txt` without a committed Markdown file.

Install the `[docs]` extra from `pyproject.toml` into `.docs-venv` and run the same documentation gates that `.github/workflows/docs.yml` executes:

```sh
uv venv --python 3.12 .docs-venv
python3 - <<'PY'
import subprocess, tomllib
with open("pyproject.toml", "rb") as f:
    deps = tomllib.load(f)["project"]["optional-dependencies"]["docs"]
subprocess.check_call(["uv", "pip", "install", "--python", ".docs-venv/bin/python", *deps])
PY

.docs-venv/bin/sternbild-docs check-headings
.docs-venv/bin/python tools/docs/generate_piece_reference.py --check
.docs-venv/bin/python tools/registry/registry.py --check
.docs-venv/bin/python tools/docs/bound_tables.py --check
.docs-venv/bin/python tools/docs/check_doc_references.py
.docs-venv/bin/mkdocs build --strict
```

To check public Python and C reference coverage locally, run `.docs-venv/bin/python tools/docs/check_api_reference.py`.

Start a live local preview on `127.0.0.1:4450` to inspect edits in a browser. The server reloads when files in `docs/`, `sdk/python/caliper/`, `sdk/instrument/include/caliper/`, or `sdk/c/include/caliper/` change.

```sh
.docs-venv/bin/mkdocs serve -a 127.0.0.1:4450
```

See [Code Conventions](code-conventions.md) for documentation rules and [CI](ci.md) for workflow checks.

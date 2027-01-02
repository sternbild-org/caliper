# Caliper SDK Package

Caliper SDK installs as the `caliper-sdk` CMake package, version 0.3.0. An instrument builds against the package from its own folder with `find_package(caliper-sdk)` and `caliper_add_instrument()`. It needs nothing else from the Caliper source tree. Caliper App runs on macOS 14 (Sonoma) or later, and an instrument built against the package targets the same minimum unless its project chooses another. [Caliper SDK Version](../development/compatibility-and-epochs.md#caliper-sdk-version) describes how the Caliper SDK version relates to the Instrument ABI epoch.

## Installation

Install the package from a core build folder:

<!-- recipe -->
```sh
cmake --preset release
cmake --build --preset release
cmake --install cmake-build-release --prefix <sdk prefix> --component sdk
```

The package records the version and the absolute path of the libtorch of the build that installed it. If you use the package on another machine, or if that libtorch moves, set `-DCALIPER_TORCH_DIR=<libtorch root>` to a copy of the same version (see [Variables](#variables)). A package installed from a build with `CALIPER_WITH_TORCH=OFF`, such as the `release-notorch` preset, names no libtorch and cannot build instruments that link it.

## Installed Files

<!-- by hand: The install() rules in CMakeLists.txt and cmake/CaliperUiStack.cmake set the destinations. -->
| Destination | Contents |
|---|---|
| `include/` | Instrument ABI headers, interchange types, service headers, C++ sugar, and adapters in `caliper/` |
| `include/caliper-testing/` | The fixture host (`caliper/fixture_host.h`) |
| `include/caliper-testing/doctest/` | The doctest header (`doctest.h`) |
| `share/caliper-sdk/licenses/` | The doctest license (`doctest-LICENSE.txt`) |
| `lib/cmake/caliper-sdk/` | The package files, including `caliper_add_instrument()` |
| `share/caliper-sdk/examples/hello_world/` | The build file, manifest, and source of the `examples/hello_world/` instrument |
| `share/caliper-sdk/examples/hello_world/tests/` | The test source (`test_hello_world.cpp`) |
| `share/caliper-sdk/examples/mnist/` | The build files, manifest, source, and platform headers of the `examples/mnist/` instrument |
| `share/caliper-sdk/ui_stack/` | The pinned sources of ImGui, ImPlot, ImPlot3D and ImGuiFileDialog with their licenses, and `ui_stack.txt`, the inputs of the [UI-stack hash](#ui-stack-hash) |

The SDK install places the `hello_world` and `mnist` example instrument sources under `share/caliper-sdk/examples/`. The examples use the target name as the manifest stem. `OUTPUT_NAME` can change the stem. The package does not require a matching C++ class name. The `caliper new <name>` command generates its starter project from the `examples/hello_world/` template embedded at build time.

## Package Usage

Copy `examples/my_instrument/` with its manifest and `tests/` folder. Its `CMakeLists.txt` finds the package and calls `caliper_add_instrument()`. The test links the library and calls its descriptor with the [fixture host](cpp-sugar.md#fixture-host-tdd-recipe).

```cmake
--8<-- "examples/my_instrument/CMakeLists.txt:project"
--8<-- "examples/my_instrument/CMakeLists.txt:package"
--8<-- "examples/my_instrument/CMakeLists.txt:target"
```

Configure the instrument with the prefix on `CMAKE_PREFIX_PATH` ([Hello World](hello-world.md#build)):

<!-- recipe -->
```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH=<sdk prefix>
cmake --build build
```

`find_package(caliper-sdk 0.3)` accepts an installed package with major version 0 at or above 0.3. `find_package(caliper-sdk)` with no version accepts any installed package. While the major version is 0, that includes a later 0.x package built for another Instrument ABI epoch. In that case `caliper_add_instrument()` stops the configure step, because the `abi_epoch` of the manifest must equal the epoch of the package.

### Targets

<!-- by hand: CMakeLists.txt exports the targets and sdk/instrument/cmake/caliper-ui-stack.cmake adds an alias. -->
| Target | What it gives |
|---|---|
| `caliper::sdk` | The headers under `<prefix>/include/caliper/`. It compiles nothing. |
| `caliper::sdk_testing` | The fixture host and doctest, for the tests of an instrument without a window. See [C++ Sugar](cpp-sugar.md). |
| `caliper::ui_stack` | A static library compiled inside the build of the instrument from the pinned sources, with position-independent code and the UI-stack definitions of Caliper App. It holds no GLFW or ImGui backend. An instrument draws into the ImGui context of the app and never talks to a window or a graphics backend. |

The UI stack ships as sources because a prebuilt static library would tie every instrument to the Caliper SDK toolchain. For example, on Windows a Release `/MD` library cannot link into a Debug instrument that uses ImGuiFileDialog's STL types. The instrument compiles the sources with its own toolchain. The UI-stack hash identifies the source pins, configuration headers, generated draw source, and compile definitions.

### Variables

The `@` signs mark configure inputs. The macOS value in the table is the default. The package records the deployment target of the build that installs it.

<!-- by hand: sdk/instrument/cmake/caliper-sdk-info.cmake.in uses set() with values from the build. -->
| Variable | Version or Input | Meaning |
|---|---|---|
| `CALIPER_SDK_VERSION` | `0.3.0` | The Caliper SDK version |
| `CALIPER_SDK_ABI_EPOCH` | `4` | The Instrument ABI epoch that the headers target |
| `CALIPER_UI_STACK_HASH` | `@CALIPER_UI_STACK_HASH@` | The [UI-stack hash](#ui-stack-hash) |
| `CALIPER_UI_STACK_DEFINITIONS` | `@CALIPER_UI_STACK_DEFINITIONS@` | The UI-stack compile definitions of Caliper App |
| `CALIPER_TORCH_VERSION` | `@CALIPER_TORCH_VERSION@` | The libtorch version of Caliper App, or empty when the package builds without libtorch |
| `CALIPER_TORCH_DIR` | `@CALIPER_TORCH_DIR@` | The package records the absolute path to the libtorch of the build that installs it. This is the default for the cache variable. Use `-DCALIPER_TORCH_DIR=<libtorch root>` to point to another copy of the same version. |
| `CALIPER_MACOS_MIN` | `14.0` | The minimum macOS of Caliper App. On macOS the package uses this value for `CMAKE_OSX_DEPLOYMENT_TARGET` if the project, `-DCMAKE_OSX_DEPLOYMENT_TARGET`, and the `MACOSX_DEPLOYMENT_TARGET` environment variable supply no value. |

## `caliper_add_instrument()`

<!-- fragment: Load Caliper SDK in the CMake project. Replace `<target>` with the target name and `<source>...` with the source file list. Replace `<stem>` with the common stem of the manifest and library. Replace `<dir>` with the output directory. Keep the optional arguments you need and remove their square brackets. -->
```cmake
caliper_add_instrument(<target>
    SOURCES <source>...
    MANIFEST <stem>.caliper.toml
    [OUTPUT_NAME <stem>]
    [OUTPUT_DIRECTORY <dir>]
    [TORCH])
```

<!-- by hand: caliper_add_instrument() in sdk/instrument/cmake/CaliperAddInstrument.cmake passes the keywords to cmake_parse_arguments(). -->
| Argument | Meaning |
|---|---|
| `TORCH` | Link the libtorch that the package names. See [LibTorch Linking](#libtorch-linking). |
| `MANIFEST` | The manifest the author writes. Required. Its file name must be `<stem>.caliper.toml`, because the loader pairs a manifest with the library of the same stem. |
| `OUTPUT_NAME` | The stem of the library and the manifest. The default is `<target>`. |
| `OUTPUT_DIRECTORY` | Where the library and the stamped manifest go. The default is `instruments/` in the top build folder. A relative path starts at the current build folder. |
| `SOURCES` | The source files of the instrument. Required. |

The function builds a C++20 shared library. Its file name is `lib<stem>.dylib` on macOS, `<stem>.dll` on Windows, or `lib<stem>.so` on Linux. It links the library privately to `caliper::sdk` and `caliper::ui_stack`, and it defines `CALIPER_INSTRUMENT_EXPORT`. The library and the stamped manifest always share one folder, also under multi-configuration generators.

### Configure-Time Checks

The configure step fails, and names the manifest and the problem, when one of these is true:

- `[instrument]` lacks `id`, `name` or `version`, or one of them is not a string.
- `id` is not a valid [instrument id](manifest.md#instrument-ids), `name` is empty, or `version` is not strict semver.
- `[compat]` lacks `abi_epoch`, `abi_epoch` is not an integer of at least 1, or it differs from the Instrument ABI epoch of the package.
- `[compat].min_host` is present and is not strict semver.
- The manifest has a `[build]` table.
- `[compat].torch` is present without `TORCH`, or it differs from the libtorch version of the package.

The check reads only the scalar keys of `[instrument]` and `[compat]`. It reads them from `[table]` headers and single-line `key = value` pairs with string or integer values.

### Stamped Manifest

Beside the library, `caliper_add_instrument()` writes a copy of the manifest with a `[build]` table appended:

<!-- output: caliper_add_instrument() -->
```toml
# Written by caliper_add_instrument() when the instrument was built.
[build]
sdk = "0.3.0"
ui_stack = "<the UI-stack hash>"
```

With `TORCH`, the copy also gets `torch = "<version>"` in its `[compat]` table, unless the source already states it. The function writes the copy into the build folder at configure time and copies it beside the library after every link.

Under the Ninja and Makefile generators, a changed copy also relinks the library through `LINK_DEPENDS`. Thus the manifest beside the library never falls behind. The Xcode and Visual Studio generators ignore `LINK_DEPENDS`. After a change to the manifest alone, the copy beside the library stays stale until the next link, so delete the library or rebuild with `--clean-first`.

[Manifest](manifest.md#schema) describes the keys. [Compatibility and Epochs](../development/compatibility-and-epochs.md#versioning) describes how Caliper App uses them.

### `libtorch` Linking

With `TORCH`, `caliper_add_instrument()` does these steps:

- It fails at configure time when the package has no libtorch.
- It finds libtorch at `CALIPER_TORCH_DIR`, and it fails unless the version equals `CALIPER_TORCH_VERSION`.
- It links libtorch. On macOS it also sets the build rpath to the `lib` folder of libtorch and links `libobjc`, which the torch adapter needs.
- It copies no libtorch DLL on Windows, because the Caliper App executable carries them and an instrument never brings a second copy.

Caliper App and the SDK use the LibTorch layout in `sdk/instrument/cmake/CaliperAddInstrument.cmake`. Both accept the distribution root, a CMake package prefix or the folder that contains `TorchConfig.cmake`. The runtime library path uses the `lib` folder under the distribution root.

A process holds one libtorch, thus an instrument links the version of Caliper App or none (see [Caliper C++ View Part](../introduction/architecture.md#caliper-c-view-part)). See [MNIST Example](mnist-example.md#manifest-and-build) for a complete standalone build with `TORCH`.

## UI-Stack Hash

The hash uses the first 16 hexadecimal digits of the SHA-256 of the recipe below. Each recipe line ends with a newline.

<!-- fragment: Supply the pinned commits, file hashes and compiler definitions from the build. -->
```text
imgui_version=<IMGUI_VERSION_NUM from imgui.h>
imgui=<commit>
implot=<commit>
implot3d=<commit>
ImGuiFileDialog=<commit>
imconfig=<SHA-256 of imgui/imconfig.h>
user_config=<SHA-256 of imgui/caliper_imgui_config.h>
draw=<SHA-256 of imgui/caliper_imgui_draw.cpp>
definitions=<the UI-stack definitions, sorted and joined with ",">
```

A commit is the checked-out commit of the git checkout of the library. Without one, it is the commit that the superproject pins. Without that, it is `sha256:` followed by the SHA-256 of the main source file of the library.

The native host and the installed SDK use the same context configuration and draw source. Commit an updated pin when you change one of the pinned libraries. The core build embeds the hash in Caliper App and installs the recipe as `share/caliper-sdk/ui_stack/ui_stack.txt`.

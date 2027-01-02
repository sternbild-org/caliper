---
kind: procedure
---

# CMake Setup

This guide installs the `Caliper` CMake package (`0.1.0`), links an external C++17 project to `Caliper::Caliper` or `Caliper::Embed`, adds optional LibTorch support, and installs the standalone `caliper-embed` C view package (`caliper::embed`). See [Package Components](package-components.md) for component boundaries and header isolation rules.

## Package Installation

Build the targets for your platform and install the `cpp` component into a prefix folder. Use `release-notorch` when you do not need LibTorch in the Caliper build itself:

<!-- recipe -->
```sh
cmake --preset release-notorch
# macOS (sending, lazy Metal producer, and Embed):
cmake --build cmake-build-notorch --target caliper_cpp caliper_producer_shared caliper_embed
# Windows (sending and Embed):
cmake --build cmake-build-notorch --target caliper_cpp caliper_embed
# Linux (headless sending):
cmake --build cmake-build-notorch --target caliper_cpp

cmake --install cmake-build-notorch --prefix <prefix> --component cpp
```

Both `caliper_producer_shared` and `caliper_embed` install optionally when built, so a headless build of `caliper_cpp` alone also installs cleanly. On Apple Silicon macOS, release archives also distribute the prebuilt prefix as `Caliper-cpp-macos-arm64.tar.gz`. Extracting that archive into `<dir>` creates a top-level `caliper-cpp/` prefix folder, so pass `-DCMAKE_PREFIX_PATH=<dir>/caliper-cpp` to CMake. The `cpp` component places these files under `<prefix>`:

<!-- BEGIN generated systems behavior Caliper C++ sender library -->
| Behavior | macOS | Linux | Reason |
|---|---|---|---|
| Caliper C++ sender library | libcaliper_cpp.dylib | libcaliper_cpp.so | The native loader uses a Mach-O dynamic library on macOS and an ELF shared object on Linux. |
<!-- END generated systems behavior Caliper C++ sender library -->

<!-- by hand: The install() rules in cmake/CaliperPackage.cmake select files and target outputs. -->
| Destination | Install Rule | Output Name or Files | Contents |
|---|---|---|---|
| `lib/` | `LIBRARY` | `caliper_cpp` | Headless C++17 sender |
| `lib/` | `ARCHIVE` | `caliper_cpp` | Windows import library `caliper_cpp.lib` |
| `bin/` | `RUNTIME` | `caliper_cpp` | Windows sender `caliper_cpp.dll` |
| `lib/` | `LIBRARY OPTIONAL` | `caliper_producer` | On macOS, the sender loads `libcaliper_producer.dylib` with `dlopen` when it needs the Metal producer. |
| `include/caliper-cpp/caliper/` | `FILES` | `caliper.hpp, torch.hpp, live_net.h` | Public C++17 headers and the C header for Caliper Net |
| `include/caliper-cpp/caliper/detail/` | `FILES` | `torch_device.hpp, run_link.hpp` | Device and run interfaces |
| `include/caliper-cpp/caliper/detail/` | `FILES` | `torch_tensor.hpp` | Tensor adapter |
| `include/caliper-cpp/caliper/detail/` | `FILES` | `local_stream.hpp, torch_stream.hpp` | Linux stream headers |
| `lib/` | `LIBRARY OPTIONAL` | `caliper_embed` | macOS view runtime `libcaliper_embed.dylib` |
| `lib/` | `ARCHIVE OPTIONAL` | `caliper_embed` | Windows import library `caliper_embed.lib` |
| `bin/` | `RUNTIME OPTIONAL` | `caliper_embed` | Windows view runtime `caliper_embed.dll` |
| `include/caliper-cpp/caliper/` | `FILES` | `embed.hpp, rgba_image.hpp, embed.h, live.h, live_views.h, tensor.h, arrow_c.h` | C++17 wrapper and C headers when the build defines the embed target on macOS or Windows |
| `include/caliper-cpp/caliper/services/` | `DIRECTORY` | `sdk/instrument/include/caliper/services/` | Service headers for the same target |
| `lib/cmake/Caliper/` | `EXPORT` | `CaliperTargets.cmake` | Sender target |
| `lib/cmake/Caliper/` | `FILES` | `CaliperConfig.cmake, CaliperConfigVersion.cmake` | Package configuration and version |
| `share/caliper-cpp/` | `FILES` | `LICENSE, NOTICE` | License and notices |

## Headless Target Configuration

Copy `examples/tensor_views/` and use that folder as the project root. The program checks a tensor view on the CPU. The program needs no GPU, window or LibTorch framework. Both `Caliper::Caliper` and `Caliper::Embed` set the C++17 requirement for each target that links them.

```cmake
--8<-- "examples/tensor_views/CMakeLists.txt:project"
--8<-- "examples/tensor_views/CMakeLists.txt:package"
--8<-- "examples/tensor_views/CMakeLists.txt:target"
```

Configure and build outside this repository with `CMAKE_PREFIX_PATH`:

<!-- recipe -->
```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH=<prefix>
cmake --build build
```

## Optional LibTorch Setup

Include `<caliper/torch.hpp>` only in targets that also link LibTorch. Find `Torch` in your project. Your binary then controls the LibTorch version and ABI flags:

<!-- fragment: Supply a C++ CMake project, `train.cpp` and the installed Caliper and LibTorch packages. -->
```cmake
find_package(Caliper 0.1.0 CONFIG REQUIRED)
find_package(Torch REQUIRED)

add_executable(torch_trainer train.cpp)
target_link_libraries(torch_trainer PRIVATE Caliper::Caliper "${TORCH_LIBRARIES}")
```

`Caliper::Caliper` carries no LibTorch symbols and adds no LibTorch rpath.

## Embed Component Configuration

Copy `examples/offscreen_png/` for the [PNG example](embed-views.md#offscreen-canvas-and-png-export). The `Embed` component links both `Caliper::Caliper` and `libcaliper_embed` and adds `<caliper/embed.hpp>` and `<caliper/rgba_image.hpp>`.

```cmake
--8<-- "examples/offscreen_png/CMakeLists.txt:project"
--8<-- "examples/offscreen_png/CMakeLists.txt:package"
--8<-- "examples/offscreen_png/CMakeLists.txt:target"
```

On macOS, add `OBJCXX` to `project(...)` if your own code opens an `NSWindow` or `NSView`. Link only the Apple frameworks your window code calls, because `libcaliper_embed.dylib` carries its own framework links.

## Standalone View Package

For external projects that link only the C view library (`caliper/embed.h`, `caliper/live.h`, and `caliper/live_views.h`), install `--component embed` into a prefix folder:

<!-- recipe -->
```sh
cmake --install cmake-build-notorch --prefix <prefix> --component embed
```

Copy `examples/offscreen_canvas/` for the [C example](windowless-mode.md#offscreen-canvas-setup). Keep `main.c` and `version.c` beside `CMakeLists.txt`. The project finds `caliper-embed` and links `caliper::embed`.

```cmake
--8<-- "examples/offscreen_canvas/CMakeLists.txt:project"
--8<-- "examples/offscreen_canvas/CMakeLists.txt:package"
--8<-- "examples/offscreen_canvas/CMakeLists.txt:target"
```

Configure the external project with `-DCMAKE_PREFIX_PATH=<prefix>`. See [Package Linking](linking.md) for the full installed file tree, version checks, and torch-free install steps.

## Platform Runtime Rules

macOS, Linux, and Windows locate shared libraries through different mechanisms:

- **macOS deployment target:** Caliper requires macOS 14.0 (Sonoma) or later. Both package configurations record the build deployment target in `CALIPER_MACOS_MIN`. They apply it if neither CMake nor the environment specifies a deployment target.
- **macOS and Linux rpath:** CMake adds build-tree rpaths automatically, and `caliper_cpp` sets `@loader_path` on macOS and `$ORIGIN` on Linux. Set `-DCMAKE_INSTALL_RPATH=<prefix>/lib` on installed binaries to locate `libcaliper_cpp` and `libcaliper_embed`, and keep `libcaliper_producer.dylib` beside `libcaliper_cpp.dylib` on macOS.
- **Windows DLL placement:** Copy `caliper_cpp.dll` (and `caliper_embed.dll` for `Caliper::Embed` or `caliper::embed`) beside your executable or add `<prefix>/bin` to `PATH`.

When `Caliper::Embed` is available, `CaliperConfig.cmake` sets `CALIPER_EMBED_SHARED_LIB` to the installed `caliper_embed` shared library path (`caliper_embed.dll` on Windows). On Windows with CMake 3.18–3.20, use that variable to stage both DLLs without `$<TARGET_RUNTIME_DLLS:...>`:

<!-- fragment: Define `my_viewer` in the CMake project. Import `Caliper::Caliper` and set `CALIPER_EMBED_SHARED_LIB` to the installed embed library path. -->
```cmake
if(WIN32)
    add_custom_command(TARGET my_viewer POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:Caliper::Caliper> $<TARGET_FILE_DIR:my_viewer>
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CALIPER_EMBED_SHARED_LIB}" $<TARGET_FILE_DIR:my_viewer>
    )
endif()
```

For pure C programs and FFI hosts in Swift or Rust, see [Package Linking](linking.md) and [Program Embedding](embedding.md).

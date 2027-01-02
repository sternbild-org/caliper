# Program Embedding

A program that owns its own window runs Caliper instruments inside a view of
that window through the Caliper C++ view part. It links the `caliper-embed` package, a
shared library with a C interface, and drives the core with five calls from its
own event loop. This guide builds that program outside this repository, from the
package to a first windowless run.

```mermaid
flowchart LR
    pkg["caliper-embed Package"] -->|link| host["Host Program"]
    host -->|create core and attach canvas| core["Caliper C++ View Part Core"]
    core -->|load instrument| instrument["Instrument"]
    host -->|one frame per tick| core
```

The embedding program links the package, then creates the core, attaches a canvas, loads an instrument, and pumps frames.

The contract behind each step is in [Caliper C++ View Part Reference](embedding-api.md).
The C interface (`caliper/embed.h`, `caliper/live.h`, and `caliper/live_views.h`) exposes a stable C ABI with no C++ types in its signatures. As a result, it also works from Swift, Rust, or any language that can call C.
C++17 programs can use the move-only RAII wrapper in [Window and Offscreen Views](embed-views.md) (`Caliper::Embed`, `<caliper/embed.hpp>`).
`examples/embed_host` is a complete program that follows this guide.
For deeper task walkthroughs, see [Package Linking](linking.md), [Core Frame Loop](frame-loop.md), [Windowless Mode](windowless-mode.md), and [Host Services](host-services.md).

The steps use macOS with Metal. Windows uses the same package with Vulkan
(`caliper_embed.dll`).

## Installation

Build the core and install the `embed` component into a prefix of your choice.
The prefix can match the Caliper SDK prefix or use a separate folder.

<!-- recipe -->
```sh
cmake --preset release
cmake --build cmake-build-release --target caliper_embed
cmake --install cmake-build-release --prefix <prefix> --component embed
```

The prefix then holds the library (`lib/libcaliper_embed.dylib`), the headers
under `include/caliper-embed/caliper/` and the CMake package under
`lib/cmake/caliper-embed/`.

## CMake Linking

`find_package(caliper-embed)` gives one target, `caliper::embed`, which brings
the library and the include root. Nothing else of Caliper needs linking,
because the core's dependencies (DuckDB, ImGui, GLFW and the rest) live inside
the library. The library exports only the C functions of the embed headers.
Copy `examples/embed_host/` and run CMake in that folder. These sections select the package and link the macOS window code in `main.mm`.

```cmake
--8<-- "examples/embed_host/CMakeLists.txt:project"
--8<-- "examples/embed_host/CMakeLists.txt:language"
--8<-- "examples/embed_host/CMakeLists.txt:package"
--8<-- "examples/embed_host/CMakeLists.txt:window"
--8<-- "examples/embed_host/CMakeLists.txt:frameworks"
```

<!-- recipe -->
```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH=<prefix>
cmake --build build
```

The program finds the library through the rpath that CMake adds to binaries in
their build folder. An installed copy needs an rpath that reaches
`<prefix>/lib`, because the install name of the library is
`@rpath/libcaliper_embed.dylib`.

## Version Check

`caliper/embed.h` carries the version of the header you compiled against.
The loaded library reports its version through `caliper_embed_api_version()`.
Call `check_embed_version()` before you create a core.
The check prints an error to `stderr` and returns `0` for a different major
version or an older minor version. If it returns `0`, stop initialization.

```c
--8<-- "examples/offscreen_canvas/version.c:check"
```

The encoding and the rule are in [Versions](embedding-api.md#versions).

## Core Frame Loop

Create one core, attach one canvas, load an instrument, and then pump one frame per
tick of your own loop. The canvas is either your native view (`NSView*` on
macOS, `HWND` on Windows) with `CALIPER_CANVAS_WINDOW`, or an offscreen target
with `CALIPER_CANVAS_OFFSCREEN`. The offscreen target takes no view and opens
nothing on screen. This example uses the offscreen form.

<!-- fragment: Include `<caliper/embed.h>` and `<stdio.h>` in the host program. Place the calls in a `void` function because the failure paths use `return;`. Replace `<instruments>` and `<data>` with their directory paths. -->
```c
CaliperCoreDesc desc = { .struct_size = sizeof desc };
desc.renderer        = CALIPER_RENDERER_DEFAULT;   /* Metal on macOS */
desc.instruments_dir = "<instruments>";            /* searched first */
desc.data_dir        = "<data>";                   /* metrics, artifacts, imgui.ini */
CaliperCore* core = caliper_core_create(&desc);
if (!core) return;

CaliperCanvasDesc canvas = { .struct_size = sizeof canvas };
canvas.mode = CALIPER_CANVAS_OFFSCREEN;
canvas.width = 1280; canvas.height = 800; canvas.content_scale = 1.0f;
if (!caliper_core_attach_canvas(core, NULL, &canvas)) {
    fprintf(stderr, "%s\n", caliper_core_last_error(core));
    caliper_core_shutdown(core);
    return;
}

caliper_core_load_instrument(core, "ai.caliperapp.hello-world");
for (int i = 0; i < 60; ++i)
    caliper_core_frame(core);                  /* one frame per call */
caliper_core_shutdown(core);
```

For a window, pass your view and its size in physical pixels to
`caliper_core_attach_canvas`. Call `caliper_core_frame` from a timer or display
link. Translate the input of your toolkit into `CaliperInputEvent` values for
`caliper_core_event`. `examples/embed_host` does this for AppKit and Win32.

The core looks for instruments in `instruments_dir`, then in the folders of
`CALIPER_INSTRUMENT_PATH`, then in the user instruments folder, and last in
bundled instruments. A macOS app bundle uses `Contents/PlugIns` when that folder
exists, and other binaries use an `instruments` folder beside the executable.

Before an instrument loads, the core checks compatibility
([Compatibility and Epochs](../development/compatibility-and-epochs.md)). The
Instrument ABI epoch must match the core. The core must have a host compatibility
version that is not lower than any minimum in the manifest. The UI-stack hash must
match when both sides provide one, and any LibTorch version in the manifest must
match the core. A torch-free core refuses every instrument that declares a
LibTorch version. The core must provide every required service, and any data
schema in the manifest must not be lower than the stored schema. An instrument
built against Caliper SDK (`caliper-sdk`) from the same core build matches the
epoch, UI-stack hash, and LibTorch version.

Without `data_dir`, the core keeps its stores in the app-data folder. This is
the folder that `CALIPER_DATA_DIR` names when it is set. Otherwise it is the
Caliper data folder of the operating system.

## Windowless Mode

`embed_host` runs the whole path on a machine where no window may open. Build
it against the package as above. Put the `hello_world` fixture (or any instrument built
from the same core build) in a folder, and run its offscreen mode:

<!-- recipe -->
```sh
cp -R examples/embed_host <work>/embed_host
cmake -S <work>/embed_host -B <work>/embed_host-build -DCMAKE_PREFIX_PATH=<prefix>
cmake --build <work>/embed_host-build
CALIPER_EMBED_OFFSCREEN=1 CALIPER_EMBED_INSTRUMENTS=<instruments> \
    <work>/embed_host-build/embed_host ai.caliperapp.hello-world
```

It prints the version of the library, the log lines of the core and the log
lines of the instrument. Then it prints one line with the frames it pumped and the
pixels the instrument drew. It exits with code 0 when the instrument drew.
`CALIPER_EMBED_EXIT_AFTER` sets how many seconds it runs (1 by default).

## Next Steps

- Read [Package Linking](linking.md) for Windows DLL copies, macOS rpath rules, and torch-free builds.
- Read [Core Frame Loop](frame-loop.md) for windowed `NSView*` and `HWND` canvases, input events, and built-in tensor views.
- Read [Windowless Mode](windowless-mode.md) for offscreen RGBA8 readback and `caliper_embed_install` checks.
- Read [Host Services](host-services.md) to use metrics, background jobs, artifacts, and SQL from native code.

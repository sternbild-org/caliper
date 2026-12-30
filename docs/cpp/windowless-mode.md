---
kind: procedure
---

# Windowless Mode

The Caliper C++ view part renders instruments and tensor views with `CALIPER_CANVAS_OFFSCREEN`. That mode opens no window, no Dock icon, no menu bar, and no taskbar button. Use windowless mode for automated tests, headless image export, and CI checks on machines with a GPU. C++17 hosts can also use `caliper::embed::Core::attach_offscreen()` and `render_png()` in [Window and Offscreen Views](embed-views.md).

```mermaid
flowchart LR
    host["Headless Program"] -->|CALIPER_CANVAS_OFFSCREEN| core["CaliperCore"]
    core -->|Metal or Vulkan offscreen target| tex["RGBA8 Render Target"]
    host -->|caliper_core_read_pixels| buf["Host RGBA8 Buffer"]
```

## Offscreen Canvas Setup

Use `examples/offscreen_canvas/main.c` with the [version check](linking.md#version-check) in `version.c`. [Package Linking](linking.md#cmake-configuration) gives the complete project.

Pass `NULL` for `native_view` and set `CaliperCanvasDesc.mode = CALIPER_CANVAS_OFFSCREEN`. The core initializes its Metal or Vulkan offscreen target at the requested pixel size and skips all window-system objects.

```c
--8<-- "examples/offscreen_canvas/main.c:example"
```

`CALIPER_VIEW_FLAG_RAW` draws the tensor texture 1:1 at canvas origin `(0, 0)` with no ImGui window chrome. That layout simplifies byte-exact pixel checks.

## Pixel and View Readback

The `caliper/embed.h` header provides two RGBA8 readback calls on the frame thread:

- **`caliper_core_read_pixels(core, buf, stride)`** copies the last offscreen canvas frame into `buf` (`stride >= width * 4`). It returns `1` on success. It returns `0` when the canvas is not offscreen, `buf` is `NULL`, or `stride` is too small.
- **`caliper_core_view_readback(core, name, buf, buf_bytes)`** copies one tensor view texture directly (`width * height * 4` bytes) with no ImGui overlay. Query the texture size first with `caliper_core_view_info(core, name, &info)`.

After you load a library instrument offscreen, pump at least two frames before readback. ImGui windows settle their layout on the second frame.

## `embed_host` Offscreen Execution

`examples/embed_host` implements a full windowless path in `examples/embed_host/embed_host.h`. When `CALIPER_EMBED_OFFSCREEN=1` is set, `main()` runs `embed_run_offscreen()` before it initializes `NSApplication` or a Win32 window class.

<!-- recipe -->
```sh
CALIPER_EMBED_OFFSCREEN=1 \
CALIPER_EMBED_INSTRUMENTS=<instruments> \
CALIPER_EMBED_EXIT_AFTER=1 \
  <work>/embed_host-build/embed_host ai.caliperapp.hello-world
```

The binary prints the embed library version and routes core and instrument logs to `stderr`. It pumps frames at about 60 Hz for `CALIPER_EMBED_EXIT_AFTER` seconds (default `1`). It then reads back the final 1280 by 800 frame and counts pixels that have a red, green, or blue channel above `80`. It does not check the alpha channel. It exits with code `0` when the instrument drew pixels, and `1` on any refusal or blank frame.

<!-- BEGIN generated registry env CALIPER_EMBED -->
| Variable | Effect |
|---|---|
| `CALIPER_EMBED_INSTRUMENTS` | Sets the instruments folder that the `embed_host` example passes in `CaliperCoreDesc.instruments_dir`. |
| `CALIPER_EMBED_EXIT_AFTER` | Closes the `embed_host` example after the given number of seconds. Offscreen mode defaults to `1` second. |
| `CALIPER_EMBED_OFFSCREEN` | Set to any non-zero value to run `embed_host` with an offscreen canvas and no window. |
<!-- END generated registry env CALIPER_EMBED -->

For `CALIPER_EMBED_OFFSCREEN`, “non-zero” means any nonempty string except the exact string `0`. The example does not parse a number. `CALIPER_EMBED_INSTRUMENTS` sets `CaliperCoreDesc.instruments_dir`, the first search folder.

## Renderer Refusals and CI Verification

The Caliper C++ view part has no CPU or OpenGL fallback renderer. If Metal or Vulkan cannot start a GPU device, `caliper_core_attach_canvas()` returns `0`. `caliper_core_last_error(core)` then names the backend and reason ([Renderer Refusals](../reference/refusal-messages.md#renderer-refusals)). With default renderer selection, `CALIPER_RENDERER=gl` causes `caliper_core_create()` to return `NULL`. An explicit supported renderer takes precedence.

On macOS and Windows, the CTest target `caliper_embed_install` (`tests/install/embed_install/run.cmake`, label `embed`) installs `--component embed` into an isolated folder. CMake does not define `caliper_embed` (`--component embed`), `examples/embed_host`, or `caliper_embed_install` on Linux. On macOS, the test checks exported symbols. It then builds `examples/embed_host` outside the tree and runs it offscreen on `ai.caliperapp.hello-world`:

<!-- recipe -->
```sh
ctest --test-dir cmake-build-release -R caliper_embed_install --output-on-failure
```

On a machine without a GPU, `caliper_embed_install` reports Skipped unless the environment variable `CALIPER_REQUIRE_GPU=1` turns that skip into a failure. To set the work folder path, pass `-DCALIPER_EMBED_PROBE_DIR=<path>` when you configure CMake. `CALIPER_EMBED_PROBE_DIR` is a CMake cache variable, not an environment variable.

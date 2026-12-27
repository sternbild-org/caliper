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

Pass `NULL` for `native_view` and set `CaliperCanvasDesc.mode = CALIPER_CANVAS_OFFSCREEN`. The core initializes its Metal or Vulkan offscreen target at the requested pixel size and skips all window-system objects.

```c
#include <caliper/embed.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

int main(void) {
    const int width = 640;
    const int height = 400;

    CaliperCoreDesc desc = { .struct_size = sizeof desc };
    desc.renderer = CALIPER_RENDERER_DEFAULT;
    CaliperCore* core = caliper_core_create(&desc);
    if (!core) {
        fprintf(stderr, "caliper_core_create failed\n");
        return 1;
    }

    CaliperCanvasDesc canvas = { .struct_size = sizeof canvas };
    canvas.mode          = CALIPER_CANVAS_OFFSCREEN;
    canvas.width         = width;
    canvas.height        = height;
    canvas.content_scale = 1.0f;
    if (!caliper_core_attach_canvas(core, NULL, &canvas)) {
        fprintf(stderr, "attach_canvas failed: %s\n", caliper_core_last_error(core));
        caliper_core_shutdown(core);
        return 1;
    }

    float ramp[64 * 64];
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            ramp[y * 64 + x] = (float)(x + y) / 126.0f;
        }
    }
    CaliperTensor t = { .struct_size = sizeof t };
    t.data = ramp;
    t.dtype = CALIPER_DT_F32;
    t.ndim = 2;
    t.shape[0] = 64;  t.shape[1] = 64;
    t.strides[0] = 64; t.strides[1] = 1;
    t.device = CALIPER_DEV_CPU;

    CaliperViewDesc v = { .struct_size = sizeof v };
    v.name = "ramp";
    v.tensor = &t;
    v.colormap = 0;
    v.vmin = 0.0f;
    v.vmax = 1.0f;
    v.flags = CALIPER_VIEW_FLAG_RAW;
    if (!caliper_core_view_tensor(core, &v)) {
        fprintf(stderr, "view_tensor failed: %s\n", caliper_core_last_error(core));
        caliper_core_shutdown(core);
        return 1;
    }

    caliper_core_frame(core);

    uint8_t* pixels = (uint8_t*)calloc((size_t)width * (size_t)height * 4u, 1u);
    int ok = caliper_core_read_pixels(core, pixels, width * 4);
    printf("read_pixels=%d top_left=(%u,%u,%u,%u)\n",
           ok, pixels[0], pixels[1], pixels[2], pixels[3]);
    free(pixels);

    caliper_core_shutdown(core);
    return ok ? 0 : 1;
}
```

`CALIPER_VIEW_FLAG_RAW` draws the tensor texture 1:1 at canvas origin `(0, 0)` with no ImGui window chrome. That layout simplifies byte-exact pixel checks.

## Pixel and View Readback

The `caliper/embed.h` header provides two RGBA8 readback calls on the frame thread:

- **`caliper_core_read_pixels(core, buf, stride)`** copies the last offscreen canvas frame into `buf` (`stride >= width * 4`). It returns `1` on success. It returns `0` when the canvas is not offscreen, `buf` is `NULL`, or `stride` is too small.
- **`caliper_core_view_readback(core, name, buf, buf_bytes)`** copies one tensor view texture directly (`width * height * 4` bytes) with no ImGui overlay. Query the texture size first with `caliper_core_view_info(core, name, &info)`.

After you load a library instrument offscreen, pump at least two frames before readback. ImGui windows settle their layout on the second frame.

## `embed_host` Offscreen Execution

`examples/embed_host` implements a full windowless path in `examples/embed_host/embed_host.h`. When `CALIPER_EMBED_OFFSCREEN=1` is set, `main()` runs `embed_run_offscreen()` before it initializes `NSApplication` or a Win32 window class.

```sh
CALIPER_EMBED_OFFSCREEN=1 \
CALIPER_EMBED_INSTRUMENTS=<instruments> \
CALIPER_EMBED_EXIT_AFTER=1 \
  <work>/embed_host-build/embed_host ai.caliperapp.hello-world
```

The binary prints the embed library version and routes core and instrument logs to `stderr`. It pumps frames at about 60 Hz for `CALIPER_EMBED_EXIT_AFTER` seconds (default `1`). It then reads back the final 1280 by 800 frame and counts pixels above channel value `80`. It exits with code `0` when the instrument drew pixels, and `1` on any refusal or blank frame.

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

The CTest target `caliper_embed_install` (`tests/install/embed_install/run.cmake`, label `embed`) installs `--component embed` into an isolated folder. On macOS, it checks exported symbols. It then builds `examples/embed_host` outside the tree and runs it offscreen on `ai.caliperapp.hello-world`:

```sh
ctest --test-dir cmake-build-release -R caliper_embed_install --output-on-failure
```

On a machine without a GPU, `caliper_embed_install` reports Skipped unless `CALIPER_REQUIRE_GPU=1` turns that skip into a failure. Set `CALIPER_EMBED_PROBE_DIR` to control the work folder path.

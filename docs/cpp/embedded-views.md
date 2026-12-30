---
kind: concept
---

# Embedded Views

`Caliper::Embed` lets a C++17 application render Caliper tensor views, live sessions, and library instruments directly inside its own native window or an offscreen target. The header `<caliper/embed.hpp>` provides a move-only `caliper::embed::Core` class over `libcaliper_embed` with zero UI or image-library dependencies.

```mermaid
flowchart LR
    app["C++17 Host Application"] -->|Core RAII calls| core["caliper::embed::Core"]
    core -->|attach_window| win["NSView or HWND (Metal or Vulkan)"]
    core -->|attach_offscreen| off["Offscreen Target (RGBA8 Readback and PNG)"]
    sess["caliper::Session"] -->|attach| core
    app -->|view_tensor and show_*| core
```

Your application owns its event loop and native window while `Core` manages the GPU renderer, ImGui context, crash guard, and view state. `Core` wraps a stable C ABI (`caliper/embed.h`, `caliper/live.h`, and `caliper/live_views.h`) with no C++ types in its signatures. As a result, the same shared library also works from Swift, Rust, or any language that can call C. See [Program Embedding](embedding.md), [Core Frame Loop](frame-loop.md), [Windowless Mode](windowless-mode.md), [Host Services](host-services.md), and [Caliper C++ View Part Reference](embedding-api.md) for the C interface directly.

## Core Lifecycle and Threads

Construct a core with `caliper::embed::Core core(opts)` or use `Core::try_create(opts)` for setup with no exception. The C ABI underneath allows one live `CaliperCore` per process at a time. A second concurrent creation fails until the first core calls `shutdown()` or leaves scope.

`Core` is move-only, and its destructor detaches any live session and calls `caliper_core_shutdown()` before it frees log or crash callback objects. Every method on `Core` runs on one frame thread, and `core.get_service()` follows that rule. Other functions, callbacks, and service tables follow separate thread rules:

- The free functions `caliper::embed::api_version()` and `caliper::embed::colormap_lut()` run on any thread with no live core.
- The free PNG helpers `encode_png()` and `write_png()`, and `RgbaImage::save_png()`, run on any thread with no live core.
- The core calls `CoreOptions::on_log` on the frame thread for core diagnostics and on any thread for instrument log lines.
- Service tables that `core.get_service()` returns follow their C service rules ([Service Catalog](../instruments/services/service-catalog.md)). For example, `caliper.metrics.v1_1` runs on any thread except the frame thread.

## Window and Offscreen Canvases

A core draws after you attach exactly one canvas:

- **Native window (`attach_window`):** Pass `NSView*` on macOS or `HWND` on Windows with physical size and `content_scale`. Forward pointer, scroll, key, text, focus, and resize events through `Core` input helpers, then call `frame()` once per display tick.
- **Offscreen target (`attach_offscreen`):** Pass width, height, and optional `content_scale` with no OS window handle. Offscreen mode opens no Dock icon, menu bar, or taskbar button. It fits automated tests and headless image output on GPU machines.

When a window resizes or changes display DPI, call `core.resize(width, height, scale)` with physical pixel dimensions.

## Canvas and Live Stream Attachment

The first two calls attach a canvas. The other calls attach a live stream on macOS. The stream can come from a `caliper::Session`, a Caliper Py process, or a `caliper serve` hub. On Windows, use `view_tensor()` and `show_*()` to supply views directly.

<!-- BEGIN checked cpp_headers attachments embed Core -->
| Attachment Call | Purpose |
|---|---|
| `core.attach_window(native_view, width, height, content_scale)` | Attaches a [native window](#window-and-offscreen-canvases) as the canvas. |
| `core.attach_offscreen(width, height, content_scale)` | Attaches an [offscreen canvas](#window-and-offscreen-canvases) for image output. |
| `core.attach_session(session_name, data_root)` | Attaches to a macOS POSIX shared-memory live session by its token. `data_root` is the data folder of the session, or empty for the default one |
| `core.attach_pid(pid, data_root)` | Finds and attaches to the local macOS session opened by a process ID |
| `core.attach_url(url)` | Accepts a `ws://` stream link or an `http://` page link with a valid token on `127.0.0.1` or `localhost`. The WebSocket path must be `/v3/stream`. |
| `core.attach(session)` | Attaches via WebSocket when `session.serving()` is true, else via POSIX shared memory when `session.local_open()` is true |
<!-- END checked cpp_headers attachments embed Core -->

When a live stream attaches, `core.frame()` polls the stream automatically before each render pass. You can also call `core.poll()` explicitly, pause live updates with `core.set_paused(true)`, inspect metrics with `core.live_status()`, and disconnect with `core.detach()`.

## Direct In-Process Views

When your data already lives in the same process, pass `caliper::TensorView` directly into `Core` with no transport copy:

- `view_tensor()` draws a 2-D `F32` heatmap or 3-D `U8` RGBA image through the Caliper C++ view table. It supports Metal zero-copy when given a `TensorView::from_metal()`.
- `show_heatmap()`, `show_image()`, `show_points()`, `show_series()`, and `show_histogram()` push typed snapshots through `caliper_core_live_apply()`.

For `show_heatmap()`, when `LiveApplyOptions::vmin` or `vmax` stays unset, `Core` enables automatic range calculation for a contiguous CPU `F32` tensor or explicit `stats`. For `show_points()`, `Core` enables automatic range calculation only when `vmin` or `vmax` stays unset and you pass `aux` with `LivePointsOptions::label_count == 0`. It then uses explicit `stats` or computes bounds from `aux` (not `xyz`) when `aux` is a contiguous CPU `F32` tensor. When you omit `aux` or set `label_count > 0`, `Core` does not enable automatic range flags even with explicit `stats`. `show_points()` also pads contiguous CPU `(N, 2)` float tensors to `(N, 3)` automatically.

## Readback and Standalone PNG Export

The header `<caliper/rgba_image.hpp>` defines `caliper::embed::RgbaImage`. You can include it directly or through `<caliper/embed.hpp>`. The caller can set `width`, `height` and `pixels` directly.

On an offscreen canvas, `core.read_pixels()` returns an `RgbaImage` that holds the last rendered frame. `core.view_readback(name)` and `core.live_view_readback(name)` read one view texture directly without window chrome, and `core.live_view_values(name)` reads back raw float series or histogram values.

`<caliper/embed.hpp>` includes a self-contained RFC 1950 / 1951 / 2083 8-bit RGBA PNG encoder with no `libpng` or `zlib` dependency. Call `core.render_png(path, settle_frames)` to pump frames, read back the offscreen canvas, and save a PNG file. Call `encode_png()` or `write_png()` directly on any RGBA buffer.

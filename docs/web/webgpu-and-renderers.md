---
kind: concept
---

# WebGPU and Renderers

Caliper JS provides two renderers inside `<caliper-view>`: native Caliper views compiled to WebAssembly with WebGPU, and TypeScript views that draw with Canvas 2D. A page can mix both renderers. Only the WebAssembly renderer sends the `caliper-wasm-ready` event.

```mermaid
flowchart TD
    el["caliper-view"] --> check{"renderer attribute and kind"}
    check -->|"ts, multiple views, custom non-replay source or no asset base"| scene{"kind is scene"}
    c2d["TypeScript Canvas 2D"]
    check -->|"eligible single view in auto or wasm"| loader{"loader supports kind and adapter check passes or is skipped"}
    loader -->|"yes and mount returns a handle"| startup{"current handle starts"}
    startup -->|"yes"| wasm["WebAssembly Views on WebGPU"]
    startup -->|"no"| scene
    loader -->|"no or no handle"| scene
    scene -->|"yes"| notice["WebGPU Notice"]
    scene -->|"no"| c2d
```

## Two Browser Renderers

The WebAssembly module (`web/wasm/`) compiles Caliper's C++ live-view code, Dear ImGui, ImPlot, the scene core, and the graphics layer with Emscripten (`emdawnwebgpu`). Behind `HostRenderer`, `src/runtime/renderer/webgpu_renderer.cpp` and `src/compute/gfx/webgpu_backend.cpp` draw through standard `webgpu.h`. These compiled views are the only WebGPU code in Caliper JS.

The TypeScript views inside `sdk/js/views/` draw heatmaps, images, point clouds, series, and histograms on HTML Canvas 2D. They contain no WebGPU code. The browser uses its own colors for 3-D boxes. The WebAssembly views share code and fonts with Caliper App. The fonts are IBM Plex Sans Condensed and Source Code Pro. The element supplies its own header, which can change the space for the plot.

## Renderer Selection

The element reads the kind from the `kind` attribute, the stream entry or the current snapshot. The element supports three modes through its `renderer` attribute:

<!-- BEGIN checked browser renderer -->
| Mode | Behavior |
|---|---|
| `auto` (default) | Tries WebAssembly for one supported view from a URL or replay. It needs an asset base, a loader and a WebGPU adapter. |
| `wasm` | Uses the same source, asset and view requirements as `auto` but skips the adapter check. |
| `ts` | Uses Canvas 2D for supported views and displays a notice for scenes. |
<!-- END checked browser renderer -->

The element selects the TypeScript renderer for `renderer="ts"`, several series on one plate or a custom source other than a replay.
It also selects this renderer when the WebAssembly mount returns no handle.

When the mount returns a handle, the element waits for startup.
If the current handle rejects its `ready` promise, the element releases the handle and selects the TypeScript renderer.
The element ignores a rejection from a handle that it replaced or detached.
A failure after startup does not cause this switch.

The TypeScript renderer draws supported views with Canvas 2D.
Only the WebAssembly views draw a `scene` (Caliper Net wire protocol 3.2).
For a scene, the TypeScript renderer shows a notice that the view needs WebGPU and the WebAssembly views.

## WebGPU Rendering Paths

Three WebGPU constraints shape the WebAssembly renderer while visual parity with Metal and Vulkan stays intact:

- **Byte-exact WGSL colormaps.** WGSL allows up to 2.5 ULP division error and omits `isnan`. For heatmaps, the CPU computes 255 exact float thresholds against `map_f32_to_rgba8` with binary search. The WGSL compute shader (`kColormap` in `src/gpu/shaders/webgpu_programs.h`) then counts threshold crossings with eight float comparisons. It tests NaN bits directly, and thus matches the CPU reference byte for byte.
- **Instanced quad points.** WebGPU draws point primitives at one pixel. The points view draws each point as an instanced quad through `points@1` in the scene core. In 3-D, it applies depth test, size attenuation, and distance fade. The vertex shader uses the instance index to read the position and value from the points buffer.
- **Per-mount instances with shared compilation.** `caliper-views-loader.js` fetches and compiles `caliper-views.wasm` once per `assetBase` URL and shares the compiled module across every mount on the page. Each mount has its own canvas, WebGPU device and heap. Live stream mounts also have a WebSocket.

## Memory and Limits

Each WebAssembly mount starts with a 16 MiB linear heap and grows on demand up to 2 GiB. That limit covers 512 MiB of retained piece resources and two resource assemblies of up to 256 MiB each, plus pick copies and frame decode. The module retains multiple resource versions within the memory budget. Each series holds its newest 65,536 values in a fixed ring.

The graphics layer reuses released power-of-two GPU buffers across snapshots and destroys replaced textures after the last submit finishes. Pointer, wheel, keyboard, and focus listeners attach to each mount's canvas and scale its pixel store by device pixel ratio. Clipboard, multi-touch, and screen-reader hooks do not connect to the WebAssembly canvas.

The session and the WebAssembly reader use the UI piece and source fields in `src/core/session/panel_feed.h`. The raw tensor limit in [Limits](../reference/limits.md) sets the base64 limit. Each group of three bytes needs four characters, with padding for a short last group.

The app and browser use `PieceSources` in `src/runtime/blueprint_runtime/piece_sources.h`. The app keeps the tensor and gets resources from history. The standalone controller keeps the decoded bytes and receives resources with the feed. A raw source serial starts at one in each sequence. Zero identifies a source without a serial.

The session gives the step with the source binding. A standalone host can supply a step on a raw tensor if the tensor has no binding. A binding without a step takes precedence over a step on the tensor.

The session loader declares the raw tensor names in `dtype_name`. The browser reads them with `dtype_from_name`. Both hosts use `map_builder_dtype` in `blueprint_prepare.cpp` before a script reads a raw tensor with `sources.tensor`.

## Package Bundles and Builds

Caliper JS supplies browser files in `sdk/python/caliper/_web/`. The documentation uses the replay bundle at `web/docs-embed/caliper-replay.js`.
`sdk/js/build.mjs` adds `.js` to each bundle stem. Each source path starts at `sdk/js/`.

<!-- BEGIN checked build application bundles -->
| Bundle Stem | Source | Purpose |
|---|---|---|
| `caliper-view` | `index.ts` | Registers `<caliper-view>` and `<caliper-controls>`, and exports `connect`, `parseRecording`, and `ReplaySource`. |
| `caliper-widget` | `widget.ts` | `anywidget` module for `caliper.widget()`. |
| `caliper-controls-widget` | `controls-widget.ts` | `anywidget` module for `caliper.controls()`. |
| `caliper-replay` | `docs-embed.ts` | Registers `<caliper-replay>` and `<caliper-view>` for static `.calrec` pages. |
<!-- END checked build application bundles -->

Emscripten builds the WebAssembly views for WebGPU from `web/wasm/`. The file `web/wasm/emscripten-version.txt` specifies the Emscripten version.
The instrument page requires `caliper-views-loader.js`, `caliper-views.js` and `caliper-views.wasm`.

The build script `web/build.mjs` also assembles two HTML pages. The viewer `index.html` uses `web/src/page/`, inline fonts and a script that imports `caliper-view.js`. Caliper App serves `blueprint.html` from `web/src/blueprint/` at `/v0/blueprint`. This instrument page requires the WebAssembly module and WebGPU.

In a source checkout, rebuild the TypeScript bundles with `tools/package/build_web.py` (requires Node.js and npm) and verify checked-in copies with `--check`:

<!-- recipe -->
```sh
python3 tools/package/build_web.py
python3 tools/package/build_web.py --check --no-install
```

If the WebAssembly files are absent, the package and the build tools show the commands to get them.
The wheel check also lists the files that are absent.

Build the WebAssembly views with the pinned Emscripten release, or fetch the CI build into `sdk/python/caliper/_web/`:

<!-- recipe -->
```sh
python3 tools/package/build_wasm.py
python3 tools/package/fetch_wasm.py
```

If Caliper App finds no loader, **Open in browser** opens no page. Its tooltip and Activity then name `python3 tools/package/build_wasm.py`.

Set `CALIPER_WEB_DIR` to point `caliper.serve()` or Caliper App at another folder of built assets, such as a local build output folder. The module uses no threads and no `SharedArrayBuffer`, so pages need no cross-origin isolation headers.

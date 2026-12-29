# Caliper JS

Caliper JS displays live model streams and recorded runs in a web browser. The package in `sdk/js/` supplies three custom elements, `<caliper-view>`, `<caliper-controls>` and `<caliper-replay>`. Use Caliper JS to watch a training script in a browser tab or embed live views in a page or notebook. You can also share a static recording with no server.

Caliper JS works beside Caliper App and Caliper Py. Caliper Py publishes reduced tensor snapshots and run controls from a training script over the [Caliper Net](../reference/wire-protocol.md). Caliper JS consumes those streams directly from `caliper.serve()` or through a `caliper serve` hub. Caliper App also serves a Caliper Web page at `/v0/blueprint` through [Caliper API](../agents/http-api.md#get-v0blueprint) to preview saved blueprint instruments in a browser.

```mermaid
flowchart LR
    script["Caliper Py Script"] -->|caliper.serve| page["Caliper Web Page"]
    script -->|caliper.connect| hub["caliper serve Hub"]
    hub -->|WebSocket stream| page
    rec["Recording (.calrec)"] -->|static fetch| replay["caliper-replay"]
    app["Caliper App"] -->|GET /v0/blueprint| bp["Blueprint Page"]
```

## Package Entry Points

The private [Caliper JS package](../development/caliper-js-package.md#entry-points) registers the two live elements when a browser imports `@caliper/view`.
The `protocol`, `colors` and `client` entry points work without a DOM. Only tests and mock pages use `testing`.

## Browser Architecture

View elements draw snapshots or series samples from the producer. The browser runs no model code and no tensor reduction. In automatic mode, a supported single view can use WebAssembly when the browser supplies a WebGPU adapter and the module loads. Otherwise, `<caliper-view>` draws heatmaps, images, point clouds, series, and histograms with Canvas 2D in TypeScript.

Both renderers use the element header, but only a WebAssembly view sends `caliper-wasm-ready`. Elements that connect through the same live `src` on a page share a WebSocket. A replay URL selects a replay source instead. Each live WebAssembly view also opens its own data connection. After a recoverable disconnect, the shared client retries with exponential backoff from 0.5 seconds up to 30 seconds.

## Quickstart and Concepts

Start here to launch a live browser stream or understand the two browser renderers:

- [Caliper JS Quickstart](getting-started.md): Stream tensors from a Python script, open the viewer page, and verify a custom page end to end.
- [WebGPU and Renderers](webgpu-and-renderers.md): WebAssembly views on WebGPU, Canvas 2D fallback rules, WGSL colormaps, memory bounds, and asset builds.

## Guides

Each guide walks through one browser workflow with real commands and code:

- [Live View Pages](live-page-embed.md): Embed `<caliper-view>` and `<caliper-controls>` in a custom HTML page, listen for events, and serve assets with CORS headers.
- [Recording Replay](recording-replay.md): Replay static `.calrec` recordings with `<caliper-replay>`, configure fallback images, and host assets without a server.
- [Hub Streams](hub-streaming.md): Serve Caliper Web from `caliper serve`, connect multiple Python runs, inspect ended sessions, and preview blueprints from Caliper App.

## Reference

The element reference describes attributes, methods and events. The protocol specifications describe messages.

- [Caliper JS Elements](browser-elements.md): Attributes, properties, methods, events, renderer selection, and reconnection rules for `<caliper-view>`, `<caliper-controls>`, and `<caliper-replay>`.
- [Caliper Net](../reference/wire-protocol.md): Binary frame format, handshake checks, subscriptions, controls, and linked selections on `/v3/stream`.
- [Shot and Serve Commands](../reference/shot-and-serve-commands.md#caliper-serve): Command-line options and hub file layout for `caliper serve`.
- [Caliper API](../agents/http-api.md#get-v0blueprint): Browser preview routes (`/v0/blueprint` and `/v0/blueprint/{file}`) served by Caliper App.

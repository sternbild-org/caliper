---
kind: procedure
---

# Recording Replay

`<caliper-replay>` replays a recorded Caliper run (`.calrec`) in a browser with no Python process and no server. It resolves the recording URL relative to the page and loads WebAssembly views from the module folder by default. WebGPU draws each view. When WebGPU or the module is unavailable, it shows a static screenshot instead. [First Look](../introduction/first-look.md) shows a live instance on the MNIST recording.

```mermaid
flowchart LR
    rec["recording.calrec"] -->|fetch| replay["caliper-replay"]
    wasm["caliper-views.wasm"] -->|load| replay
    replay -->|WebGPU ready| grid["caliper-view Grid and Scrubber"]
    replay -->|no WebGPU or timeout| fallback["Notice and Fallback Image"]
```

## Recording File Format

A `.calrec` file holds concatenated binary frames of the [Caliper Net](../reference/wire-protocol.md) (`WELCOME`, `VIEWS`, `SNAPSHOT`, and `SERIES`). `ReplaySource` (`sdk/js/client/replay.ts`) parses those frames once, indexes snapshots by training step, and reconstructs series curves. It also computes one shared box across all 3-D point snapshots so the camera stays steady across steps.

For each view, `ReplaySource` supplies the latest snapshot at or before the selected step. The view stays empty before its first snapshot. If you move back to a step before that snapshot, the view hides the previous picture. Static recordings are read-only. The viewer sends no events over the network.

A series view shows its samples up to the selected step, each at its absolute index. The gaps in a decimated series stay empty. The timeline holds only recorded steps, and a sample without a step shows with the sample before it. If no sample of a series has a step, the sample indices are the steps.

## Rerun Recordings

The optional example `examples/python/rerun_recording.py` converts an MNIST probe or a Rerun DNA recording to a local `.calrec` file. It uses the Caliper Py encoder from this checkout. Use a separate Python environment for the Rerun SDK. Disable analytics before the first use of the SDK.

<!-- recipe -->
```sh
python -m pip install rerun-sdk==0.47.0
rerun analytics disable
PYTHONPATH=sdk/python python examples/python/rerun_recording.py probe.rrd probe.calrec --sequence step
PYTHONPATH=sdk/python python examples/python/rerun_recording.py dna.rrd dna.calrec --rank-time stable_time
```

The probe must supply one row per entity at each selected step. It logs a tensor with axes `digit` and `class` at `/scores`, and a float32 grayscale image at `/digit`. Heatmaps keep both arrays at full precision. The `/projection` points carry class IDs. The scalar at `/accuracy` uses the sequence value as its sample index and step. Thus the first sample at step 1 leaves index 0 empty.

The DNA example has a duration timeline. The `--rank-time` option sorts the distinct times and assigns step 0 to the first time. Each stamp keeps the duration in nanoseconds. The player advances one step per display frame, regardless of the time between samples.

The `beads` and `strands` views keep the local coordinates. The `helix` view applies the rotation about the z axis to both groups. Point color shows radius. The `rotation` series gives the angle in radians. The example omits the original colors, line strips, text, log times and storage metadata.

## Static Page Setup

Serve four asset groups from your web root over `https://` or loopback `http://` (`127.0.0.1` or `localhost`):

1. `web/docs-embed/caliper-replay.js` (registers `<caliper-replay>` and `<caliper-view>`).
2. Your `.calrec` file, such as `examples/mnist/recording/recording.calrec`.
3. The three WebAssembly files (`caliper-views-loader.js`, `caliper-views.js`, and `caliper-views.wasm`), built with `python3 tools/package/build_wasm.py` or fetched with `python3 tools/package/fetch_wasm.py`.
4. A fallback screenshot PNG, such as `web/docs-embed/mnist-fallback.png`.

Add the module script and element to your HTML page:

```html
--8<-- "examples/documentation/browser/replay.html"
```

Without `views`, `<caliper-replay>` renders every supported view that the recording declares, in recording order. `step` accepts `first` (default), `last`, or a numeric step value. `height` sets each view plate height in CSS pixels (default `280`, minimum `160`).

## Playback Controls and API

When a recording holds more than one step, `<caliper-replay>` displays a transport bar. The bar provides Play or Pause, Reset, a step slider, and the current step label. Play advances one recorded step per display frame and stops at the final step. Reset pauses playback, returns to the first step, and resets each view's camera, axes, and selection.

You can also drive playback from JavaScript:

```js
const el = document.querySelector('caliper-replay');
el.play();
el.pause();
el.seekStep(50);
el.seekIndex(0);
el.reset();
```

`el.source` returns the `ReplaySource` instance as soon as the element creates it, even before playback starts. Otherwise it returns `null`. `el.debugState()` returns read-only diagnostics: `mode` (`loading`, `live`, or `fallback`), `reason`, `steps`, `stepIndex`, `currentStep`, `playing`, `readyMs`, and plate states.

## Fallback Handling

Before `<caliper-replay>` fetches the recording or WebAssembly bundle, it checks `navigator.gpu.requestAdapter()`. If WebGPU or the WebAssembly module cannot run, the element switches to fallback mode instead of an empty box. The element also checks that each plate is ready. If the selected step precedes the first snapshot, the plate is ready as soon as its WebAssembly view subscribes. The plate can then stay empty while the other plates display their data.

In fallback mode, `<caliper-replay>` displays a clear notice above the `fallback` image (or the notice alone when `fallback` is unset). Set `fallback-text` to replace the default notice text.

<!-- by hand: CaliperReplay in sdk/js/docs-embed.ts chooses a reason when a replay check fails. READY_DEADLINE_MS in that file sets the time limit. -->
| Fallback Reason | Cause |
|---|---|
| `insecure-context` | The adapter check failed and the browser reports an insecure context. |
| `no-webgpu` | Browser exposes no `navigator.gpu`. |
| `no-adapter` | The browser exposes `navigator.gpu`, but the adapter request fails or returns no adapter. |
| `wasm-unavailable` | Loader or `.wasm` bundle failed to load from `wasm-base`. |
| `wasm-ready-timeout` | At least one plate was not ready after 30 seconds of visible page time. |
| `wasm-mount-failed` | A plate fell off the WebAssembly renderer. |
| `empty-recording` | The parser found no views after it processed the recording. |
| `no-supported-views` | No requested view matched a kind supported by `CALIPER_VIEWS_KINDS`. |

## Single-View Replay

`<caliper-view>` also accepts a `.calrec` URL directly in `src` (with optional `wasm-base` and `no-scrubber` attributes):

```html
<script type="module" src="./caliper-view.js"></script>
<caliper-view src="./mnist/recording.calrec" wasm-base="./wasm/" view="conv1.filters" height="280"></caliper-view>
```

When `<caliper-view>` loads a multi-step recording without `no-scrubber`, it adds its own Play button and step slider below the plot. Multiple `<caliper-view>` elements with the same `.calrec` URL share one `ReplaySource` instance. Unlike `<caliper-replay>`, `<caliper-view>` falls back to Canvas 2D when WebGPU is absent (except for `scene` views).

## MkDocs Documentation Hook

This documentation site serves `<caliper-replay>` assets through `docs-theme/hooks/replay_assets.py`. The hook registers the replay script, MNIST recording, and fallback image under `assets/caliper-replay/`. It adds the WebAssembly files only when the complete set exists in `CALIPER_WASM_DIR` or, by default, `sdk/python/caliper/_web/`.

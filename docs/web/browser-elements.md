# Caliper JS Elements

The source for the custom elements is in `sdk/js/`. The [browser build](../development/setup-and-build.md#caliper-js-bundles) runs in `web/`.

Caliper JS (`web/`) defines three custom elements: `<caliper-view>`, `<caliper-controls>`, and `<caliper-replay>`. The browser page that `caliper.serve()` serves, the `caliper serve --assets` hub page, and the notebook widgets of Caliper Py use `<caliper-view>` and `<caliper-controls>`. Both live elements read a [Caliper Net](../reference/wire-protocol.md) stream, and elements with the same `src` on one page share one WebSocket. The module `caliper-view.js` registers `<caliper-view>` and `<caliper-controls>` and exports `CaliperView`, `CaliperControls`, `connect`, `parseRecording`, and `ReplaySource`. The module `web/docs-embed/caliper-replay.js` registers `<caliper-replay>` and `<caliper-view>` for static `.calrec` recordings. The `web/` package uses the Apache 2.0 license, like the core.

See [Live View Pages](live-page-embed.md), [Recording Replay](recording-replay.md), [Hub Streams](hub-streaming.md), and [WebGPU and Renderers](webgpu-and-renderers.md) for task guides and renderer details.

```html
<script type="module" src="http://127.0.0.1:7341/caliper-view.js"></script>
<caliper-controls src="ws://127.0.0.1:7341/v3/stream?token=..."></caliper-controls>
<caliper-view src="ws://127.0.0.1:7341/v3/stream?token=..." view="embedding" link details></caliper-view>
```

## `<caliper-view>`

One live view of the stream. It has a header and a drawing area. The header shows the name of the view, its data view picker, a line about the view, the run state, its toggles and a status dot. Two renderers draw the area: Caliper's own views compiled to WebAssembly, which draw with WebGPU and are the only WebGPU drawing in the page, and the views of the element itself, written in TypeScript, which draw with Canvas 2D. [Renderer Selection](#renderer-selection) says which one draws a view. The header, the gestures, the events and the highlights are the same with both.

### Attributes

<!-- BEGIN checked browser attributes element -->
| Attribute | Meaning |
|---|---|
| `src` | The stream's `ws://` URL with the session token (`session=<id>` selects a hub session), or a static `.calrec` recording URL |
| `view` | The view's name. Several series share one plate when the names are separated by commas |
| `kind` | Caliper JS recognizes `heatmap`, `image`, `points`, `series`, `histogram`, `scene`, `text`, `bars` and `audio`. Without this attribute, the stream supplies the kind. A renderer can support fewer kinds. Only the WebAssembly views draw a scene on WebGPU. If they cannot draw it, the plate shows a notice |
| `height` | The element's height in CSS pixels, header included. Default 320 (also configurable through `--caliper-view-height`) |
| `renderer` | `auto` (the default), `wasm` or `ts`: which renderer draws the view, as [Renderer Selection](#renderer-selection) describes |
| `run-controls` | The header shows Pause or Resume and Step beside the run state if the producer has [controls](../reference/run-control-messages.md#controls) |
| `link` | [Linked selection](../reference/linked-selection-messages.md#linked-selection): The view sends a selection with its item space and items. It also draws the producer's selections when one of its axes carries their space |
| `details` | With `link`, the details of a selection made in this view show under it, with one row per item |
| `wasm-base` | Folder URL that holds `caliper-views-loader.js`, `caliper-views.js`, and `caliper-views.wasm`. Defaults to the stream origin or recording folder |
| `no-scrubber` | Hides the built-in Play button and step slider when `src` or `source` points to a multi-step `.calrec` recording |
<!-- END checked browser attributes element -->

The header shows the run state, such as `running` or `paused at 1200`, when the producer announces a state other than `none`. This is true with or without `run-controls`. The header disables Pause, Resume, Stop, and Step when control is unavailable, a connection is not ready or drops, or the stream ends. It also disables those buttons when the run finishes or reaches no checkpoint. The tooltip shows the reason in those cases, and the header also disables them while a Stop request waits for a reply.

A linked selection draws the selected points over the other points, which are dimmed. In a heatmap or image, it marks the rows or columns of a selected item with a band, an outline and a bar at the edge of the image. In a series, it puts markers on the selected steps.

The header has three toggles: `log` for a series or a histogram, `follow` for a series, and `rotate` for 3-D points. `rotate` is off until the user presses it. It turns the view slowly about its vertical axis, and any drag in the view stops it.

Both renderers draw 3-D points inside a box around the data. The edges of the box are a wireframe with tick labels. One edge of each axis also shows the name of the axis. A faint grid lies on the floor, the face across the vertical axis that is behind the data. The renderer draws the back edges and the grid behind the points, and the other edges and the labels in front of them. Nearer points look larger, within a factor of 0.5 to 2 of their size at the target of the camera. Points behind the target look dimmer in proportion to their distance, down to half their brightness at the far side of the data, and keep their hue. Selected points keep their full color. The camera starts at the same three-quarter view in both renderers, fitted to the data, and a double click returns to it. 2-D points have no box, cues or `rotate`.

### Renderer Selection

The Canvas views use the selection phases in `sdk/js/views/interact.ts` and the redraw layers in `sdk/js/views/base.ts`. The file `sdk/js/views/plot.ts` sets the dash pattern for a selection drag. It also sets the plot margins for series and histograms.

The element decides once the kind of the view is known. With `renderer="auto"`, the default, the WebAssembly views draw the view when the server of the stream serves their loader, the loader lists the kind of the view and the WebGPU of the browser gives an adapter. With `renderer="wasm"`, the WebAssembly views draw the kinds their loader lists, whatever the adapter.

In every other case the views of the element draw with Canvas 2D. This happens with `renderer="ts"`, without WebGPU or an adapter in `auto` mode, or when no loader lists the kind. It also happens for a `source` stream other than `ReplaySource`, for several series in one plate, or when the WebAssembly views fail to mount.

If WebGPU fails to start after the loader returns a handle, the element releases the handle and uses Canvas 2D. For a scene, the element shows a notice because only WebGPU can draw scenes.

The element views have no WebGPU path. Thus they draw a heatmap, an image, or a point cloud at Canvas 2D speed even in a browser with WebGPU. They do not draw scenes (see `kind`).

### Hub Session Choice

Caliper JS and the WebAssembly views keep the current session while the hub lists it. When they need a session, they request the ID in `session=<id>` if the hub lists that ID. The requested session can be a run that ended.

Without a match, the viewer chooses the newest of two or more live runs. If the start times are equal, it chooses the first one on the list. With one live run, the viewer sends no request. The [hub attaches a new viewer by default](../reference/wire-protocol.md#session-choice). This default stops after the viewer requests a session.

### Stream Reconnection

The live client and a replay start in the `connecting` state. The live client reports the package version from `sdk/js/package.json` when it opens a connection.

When the server confirms a different session, Caliper JS subscribes again to each requested stream. A [stream ID](../reference/data-messages.md#views) belongs to one session. Thus a new session can reuse the same name and ID.

If the WebSocket connection drops or fails to open, `<caliper-view>` retries indefinitely with exponential backoff from 0.5 seconds to a 30-second cap. Reconnection stops only when the server sends a final close code, when the session states its end in `BYE`, or when the client closes. After a `BYE` with the reason `shutdown` or `replaced`, the element connects again. While reconnection runs, the status dot changes to `reconnecting`, and the header shows `Reconnecting` beside a `Retry` button. A drawn view keeps its last canvas visible while an empty view shows `Reconnecting to stream…`. Click `Retry` or call `retry()` to cancel the current backoff timer and open a fresh connection at once.

### Properties and Methods

<!-- BEGIN checked interfaces members element CaliperView -->
| Member | Return Type | Meaning |
|---|---|---|
| `source` | `StreamClient | null` | A stream client to read from instead of the socket named by `src` |
| `dataView` | `DataView | null` | The resolved data view, or the requested data view if the producer did not resolve one yet. Set this property to request a data view, as the picker does |
| `renderer` | `string | null` | What draws the view: `wasm` for the WebAssembly views, `canvas2d` for the views of the element |
| `debugState()` | `Record<string, unknown>` | Read-only state for tests |
| `resetView()` | `boolean` | Returns a WebAssembly view to its initial camera fit, axis state, and empty selection. Returns `false` on Canvas 2D |
| `retry()` | `void` | Cancels the active reconnect timer and opens a fresh socket at once |
| `pause()` | `Promise<ControlReplyMsg | null>` | Returns the final [control reply](live-page-embed.md#run-control-replies), or `null` if the client cannot send the request |
| `resume()` | `Promise<ControlReplyMsg | null>` | Returns the final [control reply](live-page-embed.md#run-control-replies), or `null` if the client cannot send the request |
| `step(n = 1)` | `Promise<ControlReplyMsg | null>` | Returns the final [control reply](live-page-embed.md#run-control-replies), or `null` if the client cannot send the request |
| `settled()` | `Promise<void>` | Resolves once pending drawing is done |
<!-- END checked interfaces members element CaliperView -->

### Events

<!-- by hand: CaliperView has no declaration that pairs each event name with its detail type. -->
| Event | `detail` |
|---|---|
| `caliper-select` | A selection made in this view: `{"view", "type": "select", "detail"}`, the detail the producer receives |
| `caliper-dataview` | The data view the user picked in the header |
| `caliper-selection` | A SELECTION from the producer for an item space this view carries, or one made in this view: the message's `space`, `items`, `truncated`, `view`, `details` and `details_error` |
| `caliper-reply` | A CONTROL_REPLY to a control this element sent |

## `<caliper-controls>`

The controls of the session: the run state with Pause or Resume and Step, every parameter the script registered and every action. A `number` or `integer` parameter with a range shows a slider and field, but linear `integer` spans above 10,000 show only the field. The slider uses a log scale if the parameter says so. A parameter without a range shows the field only. A `boolean` shows a toggle, a `choice` shows a menu, and a `text` parameter shows a text area (up to 4,096 UTF-8 bytes, where Return submits and Shift+Return inserts a new line).

An action shows a button and its last result. The button is marked busy while the action is queued or running. The controls travel on the WebSocket of the stream, so they work while a notebook cell runs.

A change is sent as CONTROL. The control then shows the value it asked for, marked `sending`, until the CONTROLS of the producer shows the value as pending (marked `at the next step`) or applied. As a result, every viewer shows what the producer holds. While the user drags a slider, the value goes out at most 30 times a second and ends with the value where the drag stops. Every control is disabled, with the reason as its tooltip, when this viewer may not control the run.

### Attributes

<!-- BEGIN checked browser attributes controls -->
| Attribute | Meaning |
|---|---|
| `src` | The stream's `ws://` URL with a token. The token must give the [right to control](../python/stream-links.md#rights-of-a-link), or every control is disabled |
| `height` | The largest height of the panel in CSS pixels. The panel scrolls beyond it |
<!-- END checked browser attributes controls -->

### Properties and Methods

<!-- BEGIN checked interfaces members controls CaliperControls -->
| Member | Return Type | Meaning |
|---|---|---|
| `source` | `StreamClient | null` | A stream client to read from instead of the socket named by `src` |
| `controls` | `ControlsMsg | null` | The latest CONTROLS of the session, or null |
| `setParam(name: string, value: ParamValue)` | `Promise<ControlReplyMsg | null>` | Sets a parameter and returns the final reply, or `null` if the client cannot send the request. See [Parameter Replies](#parameter-replies) |
| `runAction(name: string)` | `Promise<ControlReplyMsg | null>` | Waits through `queued` for the final reply, or returns `null` if the client cannot send the request |
| `pause()` | `Promise<ControlReplyMsg | null>` | Requests a pause at the next checkpoint |
| `resume()` | `Promise<ControlReplyMsg | null>` | Resumes a paused run |
| `step(n = 1)` | `Promise<ControlReplyMsg | null>` | Runs `n` steps, then pauses |
| `debugState()` | `Record<string, unknown>` | Read-only state for tests |
<!-- END checked interfaces members controls CaliperControls -->

A final reply has the status `ok` or `error`. The producer can refuse a request and return an error. A disconnect also gives each pending call an error. See the [action example](live-page-embed.md#run-control-replies).

### Parameter Replies

Each parameter edit receives one result. Caliper JS sends edits for one parameter at most 30 times per second. When a newer edit replaces an unsent edit inside that delay, the replaced edit receives the reply of the newer edit. That reply carries the value that the producer applied. If the connection closes while an edit waits unsent, that edit ends with the same `not_attached` error reply as a sent edit.

### Events

<!-- by hand: CaliperControls has no declaration that pairs each event name with its detail type. -->
| Event | `detail` |
|---|---|
| `caliper-controls-change` | The run state, a parameter or an action changed. The value is the CONTROLS message, or null if the session has none |
| `caliper-reply` | A CONTROL_REPLY to a control this element sent, `queued` included |

## `<caliper-replay>`

Static replay shell for a recorded Caliper run (`.calrec`) with no server and no WebSocket. The bundle `web/docs-embed/caliper-replay.js` registers `<caliper-replay>` and `<caliper-view>`, and exports `CaliperReplay`, `defineReplay`, `CaliperView`, and `ReplaySource`. `<caliper-replay>` checks WebGPU availability first and loads the recording and WebAssembly views in parallel. It then renders a transport bar (Play or Pause, Reset, step slider, and step label) above a grid of `<caliper-view>` plates. If WebGPU or the WebAssembly module cannot run, the element displays a notice above the fallback screenshot. It also falls back if any plate fails to start within 30 seconds of visible time.

A view can start before its first snapshot. The plate stays empty until the selected step reaches that snapshot. See [Recording Replay](recording-replay.md) for setup and fallback details.

### Replay Attributes

<!-- BEGIN checked browser attributes docs-embed -->
| Attribute | Meaning |
|---|---|
| `src` | Path to the `.calrec` recording file, resolved relative to the page |
| `wasm-base` | Folder URL of `caliper-views-loader.js`, `caliper-views.js`, and `caliper-views.wasm`. Defaults to the folder of `caliper-replay.js` |
| `fallback` | Path to a static screenshot image shown when WebGPU or the WebAssembly bundle cannot run |
| `fallback-text` | Custom notice text that replaces the default fallback cause message |
| `alt` | Alternative text for the fallback image. Default `Recorded Caliper run` |
| `views` | Comma-separated list of view names to render in order. Without it, every supported view in the recording renders in recording order |
| `height` | Height of each view plate in CSS pixels. Default `280`, minimum `160` |
| `step` | Initial step shown on load: `first` (default), `last`, or a numeric step value |
<!-- END checked browser attributes docs-embed -->

### Replay Properties and Methods

Both scrubbers use the index range of `ReplaySource` in `sdk/js/client/replay.ts`. An index selects a position in the list of recorded steps. A seek outside the range selects the first or last position.

<!-- BEGIN checked interfaces members docs-embed CaliperReplay -->
| Member | Return Type | Meaning |
|---|---|---|
| `source` | `ReplaySource | null` | Active `ReplaySource` instance after the WebGPU check succeeds, in `loading` and `live` modes, or `null` |
| `seekIndex(index: number)` | `void` | Move the replay cursor to step array index `0..steps.length - 1` |
| `seekStep(step: number)` | `void` | Move the replay cursor to the latest recorded step at or before `step` |
| `play()` | `void` | Starts step playback (one recorded step per display frame) |
| `pause()` | `void` | Pauses step playback |
| `reset()` | `void` | Pause playback, return to the first step, and reset every plate camera, axis fit, and selection |
| `debugState()` | `Record<string, unknown>` | Read-only state for tests (`mode`, `reason`, `steps`, `stepIndex`, `currentStep`, `playing`, `readyMs`, `fallbackShown`, `views`) |
<!-- END checked interfaces members docs-embed CaliperReplay -->

## Viewer Page and Widgets

The file `sdk/js/elements.json` declares the event names for replies, view readiness, selection and data views. It also gives the default view height and the notebook traits. Both widgets use the panel traits. The view adds its own traits for the view name, kind, data view and selection.

The notebook supplies the model in `sdk/js/widget-model.ts`. Each widget stops its observers when the notebook removes it. Only the view writes a data view or selection to the model.

The Caliper JS browser page shows a `<caliper-controls>` panel above its grid when the producer announces a run state, parameter, or action. The page gives every view `link` and `details`. When the shared socket drops, the page header shows `reconnecting` beside a `Retry` button that opens a fresh connection at once. The notebook widget of `caliper.widget()` (`caliper-widget.js`) is a `<caliper-view>` with `link`, `details`, and `run-controls`. The module `caliper-controls-widget.js` is the `anywidget` module of a controls panel, with the traits `src` and `height`.

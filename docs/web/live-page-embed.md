---
kind: procedure
---

# Live View Pages

A custom HTML page can display live views and session controls directly from `caliper.serve()` or `caliper serve` with `<caliper-view>` and `<caliper-controls>`. Every element reads the [Caliper Net](../reference/wire-protocol.md) over loopback WebSocket. Elements on one page with the same `src` share a socket. Each live WebAssembly view also opens a separate data connection.

## Script Import and Elements

Load `caliper-view.js` as an ES module from the stream server or from your own static asset folder. That module registers `<caliper-view>` and `<caliper-controls>` automatically. The token of the link that `caliper.serve()` prints lets the page watch. For the controls, use the token of the [control link](../python/stream-links.md#rights-of-a-link).

```html
<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <title>Live Training Instrument</title>
  <script type="module" src="http://127.0.0.1:7340/caliper-view.js"></script>
  <style>
    .grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(360px, 1fr)); gap: 12px; }
  </style>
</head>
<body>
  <caliper-controls src="ws://127.0.0.1:7340/v3/stream?token=TOKEN"></caliper-controls>
  <div class="grid">
    <caliper-view src="ws://127.0.0.1:7340/v3/stream?token=TOKEN" view="embedding" link details run-controls></caliper-view>
    <caliper-view src="ws://127.0.0.1:7340/v3/stream?token=TOKEN" view="conv1.act" height="360" link></caliper-view>
    <caliper-view src="ws://127.0.0.1:7340/v3/stream?token=TOKEN" view="loss,val_loss" kind="series" height="260"></caliper-view>
  </div>
</body>
</html>
```

Pass a comma-separated list to `view` to draw multiple series on one plate (that plate draws with Canvas 2D). When the stream comes from a hub with multiple sessions, append `&session=<id>` to `src` to attach to one session.

Set the element height through the `height` attribute in CSS pixels (default `320`, header included). You can also set the `--caliper-view-height` CSS custom property.

## Shared Stream Client

When JavaScript code creates elements dynamically, import `connect(src)` from `caliper-view.js`. Then assign the returned client to each element's `source` property:

```js
import { connect } from 'http://127.0.0.1:7340/caliper-view.js';

const client = connect('ws://127.0.0.1:7340/v3/stream?token=TOKEN');
client.listen({
  onViews(views) {
    console.log('views:', views.map((v) => v.name));
  },
  onStatus(state) {
    console.log('status:', state);
  },
});
client.connect();

const plate = document.createElement('caliper-view');
plate.setAttribute('view', 'weights');
plate.source = client;
document.body.append(plate);
```

When an element receives a custom non-replay `source` property instead of a `src` attribute, it draws with Canvas 2D. To let `<caliper-view>` use the WebAssembly views on WebGPU, set the `src` attribute to the `ws://` URL directly.

## Linked Selection and Events

Add `link` to share item selections across views that share an item space ([Linked Selection Messages](../reference/linked-selection-messages.md#linked-selection)). Add `details` beside `link` to render producer item fields below the view where the selection occurred.

Add `run-controls` to request Pause or Resume and Step in the view header. The buttons appear when the client shows control access. The run state and permissions determine which controls you can use. During a pending pause, Stop requests cancellation. Listen for DOM events on any view or controls element to connect page logic:

```js
const view = document.querySelector('caliper-view[view="embedding"]');
const controls = document.querySelector('caliper-controls');

view.addEventListener('caliper-select', (e) => {
  console.log('local selection:', e.detail);
});

view.addEventListener('caliper-selection', (e) => {
  console.log('linked selection:', e.detail.space, e.detail.items);
});

view.addEventListener('caliper-dataview', (e) => {
  console.log('picked data view:', e.detail);
});

controls.addEventListener('caliper-controls-change', (e) => {
  console.log('controls state:', e.detail);
});
```

## Run Control Replies

Use `view.pause()`, `view.resume()` or `view.step(1)` to control the run. Use `controls.setParam(name, value)` for a parameter and `controls.runAction(name)` for an action.

Each method returns a promise. A result of `null` means that the client could not send the request. A refusal from the producer or a lost connection gives a final reply with the status `error`. Only `ok` means success.

The `caliper-reply` event can report `queued` before an action ends. The promise waits for the final reply. This example uses a script that provides the action `save checkpoint`.

```js
async function saveCheckpoint(controls) {
  const reply = await controls.runAction('save checkpoint');
  if (reply === null) return null;
  if (reply.status !== 'ok') {
    throw new Error(reply.error?.message ?? reply.error?.code ?? 'The checkpoint failed.');
  }
  return reply.message;
}
```

The client can combine rapid edits to one parameter. Each call receives a result. If a new edit replaces an unsent edit, both calls receive the final reply for the new value. If the connection closes first, each pending call receives an error with the code `not_attached`.

## Data View Selection and Renderer Overrides

Read `view.dataView` to inspect the active data view, or assign a new object to send a `VIEW_REQUEST` to the producer:

```js
view.dataView = { index: { layer: 2 } };
```

Read `view.renderer` to check whether a plate draws with `'wasm'` or `'canvas2d'`. Set `renderer="ts"` on an element to force Canvas 2D. Set `wasm-base="/path/to/wasm/"` to load the three WebAssembly files from another folder.

After a recoverable disconnect, the shared JavaScript client retries with backoff from 0.5 seconds up to 30 seconds. A drawn view keeps its last canvas visible. Call `view.retry()` to cancel the backoff timer and reconnect at once.

## Asset Hosting and CORS

The default `caliper.serve()` assets come from `sdk/python/caliper/_web/`. The hub command `caliper serve --assets <dir>` serves files from the specified folder. Use a folder that contains only public assets because static files need no token. Every HTTP request must pass the loopback `Host` check for `127.0.0.1:<port>` or `localhost:<port>`. Port 80 is optional.

A page on another loopback origin (such as `http://127.0.0.1:8000` or JupyterLab) can import `caliper-view.js` or `caliper-views-loader.js`. The server echoes that accepted `Origin` in `Access-Control-Allow-Origin` with `Vary: Origin`. On your own static server, serve `.wasm` as `application/wasm` and `.js` as `text/javascript; charset=utf-8` with the same CORS header. See [Caliper Net](../reference/wire-protocol.md#upgrade-request) for the full origin allow-list.

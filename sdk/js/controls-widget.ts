// The anywidget module of the controls panel (caliper.controls()): a
// <caliper-controls> element fed by the stream's WebSocket directly, not by
// Jupyter's message channel, so it works while a cell runs. Traits: src and
// height.
//
// src holds the watch token, because the notebook file can store each trait.
// The kernel sends the control token in a custom message when a viewer that
// watches connects. The token stays in this module: the page can read each
// attribute and each public field of the element.

import { SocketClient } from './client/socket.js';
import { defineControls, type CaliperControls } from './controls.js';

interface Model {
  get(name: string): unknown;
  on(event: string, cb: (content?: unknown) => void): void;
  off(event?: string | null, cb?: ((content?: unknown) => void) | null): void;
}

function render({ model, el }: { model: Model; el: HTMLElement }): () => void {
  defineControls();
  const panel = document.createElement('caliper-controls') as CaliperControls;
  let control: SocketClient | null = null;
  let held: string | null = null;
  const watch = () => {
    control?.close();
    control = held = null;
    panel.setAttribute('src', String(model.get('src') ?? ''));
    panel.source = null;
  };
  const resize = () => {
    const h = Number(model.get('height') ?? 0);
    if (h > 0) panel.setAttribute('height', String(h));
    else panel.removeAttribute('height');
  };
  const receive = (content?: unknown) => {
    const token = (content as { control_token?: unknown } | null | undefined)?.control_token;
    // Each viewer that connects causes a message to every panel.
    if (typeof token !== 'string' || !token || token === held) return;
    held = token;
    control?.close();
    control = new SocketClient(String(model.get('src') ?? ''), { controlToken: token });
    panel.source = control;
  };
  watch();
  resize();
  // Before the panel connects: its connection causes the message.
  model.on('msg:custom', receive);
  model.on('change:src', watch);
  model.on('change:height', resize);
  el.append(panel);
  return () => {
    model.off('msg:custom', receive);
    model.off('change:src', watch);
    model.off('change:height', resize);
    panel.remove();
    control?.close();
  };
}

export default { render };

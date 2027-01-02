// The anywidget module of caliper.widget(): it creates a <caliper-view> fed by
// the WebSocket stream directly (not by Jupyter's message channel) and writes
// the user's selection and data view back to the traits.

import { define } from './element.js';
import { events, panelTraits, viewHeight, viewTraits } from './elements.json';
import type { DataView } from './protocol/messages.js';
import { observe, type ViewModel } from './widget-model.js';

const { src, height } = panelTraits;

function render({ model, el }: { model: ViewModel; el: HTMLElement }): () => void {
  define();
  const view = document.createElement('caliper-view') as HTMLElement & { dataView: DataView | null };
  const sync = () => {
    view.setAttribute(src, String(model.get(src) ?? ''));
    view.setAttribute(viewTraits.view, String(model.get(viewTraits.view) ?? ''));
    const kind = model.get(viewTraits.kind);
    if (kind) view.setAttribute(viewTraits.kind, String(kind));
    else view.removeAttribute(viewTraits.kind);
    view.setAttribute(height, String(model.get(height) ?? viewHeight));
    // A selection in one widget highlights the same items in the others, the
    // details of a selection made here show under it, and the header has the
    // run controls (3.1): a notebook's widgets are where a person watches the run.
    view.setAttribute('link', '');
    view.setAttribute('details', '');
    view.setAttribute('run-controls', '');
  };
  sync();
  const onDataView = () => {
    const next = model.get(viewTraits.dataView) as DataView | null;
    if (next && Object.keys(next).length) view.dataView = next;
  };
  onDataView();
  const stopSync = observe(model, [src, viewTraits.view, viewTraits.kind, height], sync);
  const stopDataView = observe(model, [viewTraits.dataView], onDataView);
  view.addEventListener(events.select, (e) => {
    model.set(viewTraits.selection, (e as CustomEvent).detail);
    model.save_changes();
  });
  view.addEventListener(events.dataView, (e) => {
    model.set(viewTraits.dataView, (e as CustomEvent).detail);
    model.save_changes();
  });
  el.append(view);
  return () => {
    stopSync();
    stopDataView();
    view.remove();
  };
}

export default { render };

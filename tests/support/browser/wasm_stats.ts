// Feed one heatmap through the real module. The caller owns the mount and its page.
import type { Page } from '@playwright/test';
import { decode, encode } from '../../../sdk/js/protocol/codec.js';
import { KIND_IDS, PROTOCOL_MINOR, type Message } from '../../../sdk/js/protocol/messages.js';
import { LOADER_FILE } from '../../../sdk/js/wasm.js';

const view = 'heatmap';
const kind = KIND_IDS.heatmap;
const wire = (...messages: Message[]) => messages.map((m) => [...encode(m)]);
const NO_VIEWS = wire({ type: 'views', views: [] });

/** What a producer of the heatmap answers to a frame of the module. */
function answers(frame: number[]): number[][] {
  const msg = decode(Uint8Array.from(frame));
  if (msg.type === 'hello') {
    return wire({ type: 'welcome', role: 'producer', capabilities: [], minor: PROTOCOL_MINOR },
                { type: 'views', views: [{ id: 1, name: view, kind, sources: [] }] });
  }
  if (msg.type !== 'subscribe') return [];
  return wire({ type: 'snapshot', view, sub: msg.sub, kind, seq: 1, stamp_ns: 0,
    shape: [1, 1], data: new Float32Array([1]), data_view: {}, stats: [], axes: [],
    colormap: 0, flags: 0, vmin: 0, vmax: 1 });
}

export async function mountHeatmap(page: Page, origin: string) {
  await page.exposeFunction('heatmapAnswers', answers);
  const handle = await page.evaluateHandle(async ({ loader, view }) => {
    const { mountCaliperViews } = await import(loader);
    const { heatmapAnswers } = window as unknown as { heatmapAnswers(frame: number[]): Promise<number[][]> };
    const mount = await mountCaliperViews(document.getElementById('root'), {
      feed: 'frames', view, kind: 'heatmap',
      async onFrame(bytes: Uint8Array, target: { feedFrame(data: Uint8Array): void }) {
        for (const frame of await heatmapAnswers([...bytes])) target.feedFrame(Uint8Array.from(frame));
      },
    });
    return {
      stats: () => mount.stats as { updates?: number; error?: string; gfxBuffers?: number; gfxSpare?: number },
      feed: (frames: number[][]) => { for (const frame of frames) mount.feedFrame(Uint8Array.from(frame)); },
      destroy: () => mount.destroy(),
    };
  }, { loader: new URL(LOADER_FILE, origin).href, view });
  return {
    stats: () => handle.evaluate((mount) => mount.stats()),
    removeView: () => handle.evaluate((mount, frames) => mount.feed(frames), NO_VIEWS),
    destroy: () => handle.evaluate((mount) => mount.destroy()),
  };
}
